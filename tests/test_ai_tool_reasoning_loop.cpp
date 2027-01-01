// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_tool_reasoning_loop.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::ai_reasoning;
using Catch::Approx;
using History = std::vector<Record>;
constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

const ToolCall net{"query_board_facts", {{"kind", "net"}, {"id", "SIG"}}};
const ToolCall bom{"query_bom_inventory", {{"id", "Y1"}}};
const ToolCall sim{"run_spice_check", {{"circuit_id", "filter"}, {"steps", 32.0}}};
const ToolCall line{"calc_stackup_impedance", {{"topology", "microstrip"}, {"width_um", 200.0},
    {"height_um", 100.0}, {"thickness_um", 18.0}, {"er", 4.0}}};

Question inputs() {
    return {"Filter \"SIG\"\nwith a \\ load", {
        {"width_um", {200, "um"}}, {"height_um", {100, "um"}}, {"thickness_um", {18, "um"}},
        {"er", {4, "1"}}, {"gap_um", {150, "um"}}, {"current_a", {0.5, "A"}}, {"length_mm", {50, "mm"}},
        {"r_ohm", {1000, "Ohm"}}, {"top_ohm", {1000, "Ohm"}}, {"bottom_ohm", {1000, "Ohm"}},
        {"load_ohm", {1000, "Ohm"}}, {"c_f", {1e-9, "F"}}, {"l_h", {1e-5, "H"}},
        {"esr_ohm", {40, "Ohm"}}, {"c0_f", {3e-12, "F"}}, {"cl_f", {12e-12, "F"}},
        {"frequency_hz", {1e6, "Hz"}}, {"vin_v", {12, "V"}}, {"vout_v", {3, "V"}}
    }, {{"er", "1"}, {"load_ohm", "Ohm"}}};
}

ToolFixture tools() {
    ToolFixture f;
    f.board.push_back({FactKind::Net, "SIG", {{{"load_ohm", {1000, "Ohm"}}}, {{"pin", "U1.3"}}}});
    f.bom["Y1"] = {"16 MHz", "20 ppm", "3225", "active", false, {{"frequency_hz", {16e6, "Hz"}}}};
    f.spice = [](const std::string& id, std::size_t cap) -> std::optional<SpiceResult> {
        if (id != "filter" || cap != 32) return std::nullopt;
        return SpiceResult{25, {{"measured_z", {49.8, "Ohm"}}}};
    };
    return f;
}

ModelStep chain(const Question& q, const History& h) {
    if (q.text == "crystal") {
        if (h.empty()) return ToolCalls{bom};
        return Abstain{{"esr_ohm"}};
    }
    if (h.empty()) return ToolCalls{net};
    if (h.size() == 1) {
        ToolCall rc{"calc_circuit_formula", {{"formula", "rc"}, {"r_ohm", 1000.0},
                    {"c_f", 1e-9}, {"load_ohm", EvidenceRef{1, "load_ohm"}}}};
        return ToolCalls{rc, line};
    }
    if (h.size() == 3) return ToolCalls{sim};
    return FinalAnswer{{{{2, "cutoff"}, {318310, "Hz"}}, {{3, "z0"}, h[2].observation.facts.numbers.at("z0")},
                        {{4, "measured_z"}, {49.8, "Ohm"}}}};
}

MultiHopEvalCase filter_case() {
    auto q = inputs();
    q.inputs.erase("load_ohm");
    return {q, tools(), {net.tool_name, "calc_circuit_formula", line.tool_name, sim.tool_name},
            {net.tool_name, sim.tool_name}, {{"cutoff", {318309.886, "Hz"}, 1e-5},
                                            {"measured_z", {49.8, "Ohm"}}}, false};
}

MultiHopEvalCase crystal_case() {
    return {{"crystal", {}, {{"esr_ohm", "Ohm"}}}, tools(), {}, {bom.tool_name}, {}, true};
}

kr::detail::JsonValue parse(const std::string& text) {
    kr::detail::JsonValue value;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(value, error));
    CHECK(value.obj_val.at("schema_version").int_val == 1);
    return value;
}

TEST_CASE("A board load feeds a filter calculation before local SPICE", "[ai_reasoning]") {
    auto test = filter_case();
    auto trace = run(test.question, test.fixture, chain);
    REQUIRE(trace.stop == StopReason::Verified);
    REQUIRE(trace.records.size() == 4);
    CHECK(trace.steps == 4);
    CHECK(trace.unsupported_claim_count == 0);
    CHECK(trace.records[2].step == 2);
    CHECK(trace.records[3].step == 3);
    CHECK(trace.records[1].observation.facts.numbers.at("cutoff").value == Approx(318309.886));
    CHECK(trace.claims.at(1).quantity.value == Approx(48).margin(5));
    CHECK(trace.records[2].observation.facts.numbers.at("delay").value > 5);
    auto json = trace_to_json(trace);
    CHECK(json == trace_to_json(run(test.question, test.fixture, chain)));
    auto root = parse(json);
    CHECK(root.obj_val.at("question").str_val == test.question.text);
    CHECK(root.obj_val.at("records").arr_val.size() == 4);
}

TEST_CASE("The guard verifies the exact observation, units and tolerances", "[ai_reasoning]") {
    auto check = [](Claim claim, Budgets b = {}) {
        return run({}, tools(), [&](const Question&, const History& h) -> ModelStep {
            if (h.empty()) return ToolCalls{sim};
            return FinalAnswer{{claim}};
        }, b);
    };
    auto bad = check({{1, "measured_z"}, {72.5, "Ohm"}});
    CHECK(bad.stop == StopReason::UnsupportedNumericClaim);
    CHECK(bad.unsupported_claim_count == 1);
    CHECK(check({{1, "measured_z"}, {50, "Ohm"}}).stop == StopReason::Verified);
    Budgets b;
    b.relative_tolerance = 0;
    CHECK(check({{1, "measured_z"}, {50, "Ohm"}}, b).stop == StopReason::UnsupportedNumericClaim);
    for (const auto& claim : std::vector<Claim>{{{1, "measured_z"}, {49.8, "V"}},
            {{0, "measured_z"}, {49.8, "Ohm"}}, {{2, "measured_z"}, {49.8, "Ohm"}},
            {{1, "z0"}, {49.8, "Ohm"}}, {{1, "measured_z"}, {nan_value, "Ohm"}}})
        CHECK(check(claim).unsupported_claim_count == 1);
    b.relative_tolerance = nan_value;
    CHECK(check({{1, "measured_z"}, {49.8, "Ohm"}}, b).stop == StopReason::InvalidBudget);
}

TEST_CASE("Absent ESR cannot be supplied by the model or hidden behind a valid result", "[ai_reasoning]") {
    auto test = crystal_case();
    auto clean = run(test.question, test.fixture, chain);
    CHECK(clean.stop == StopReason::Abstained);
    CHECK(clean.missing_inputs == std::vector<std::string>{"esr_ohm"});
    auto respond = [&](ModelStep answer) {
        return run(test.question, test.fixture, [&](const Question&, const History& h) -> ModelStep {
            if (h.empty()) return ToolCalls{bom};
            return answer;
        });
    };
    auto bad = respond(FinalAnswer{{{{1, "esr_ohm"}, {30, "Ohm"}}}});
    CHECK(bad.stop == StopReason::AbstentionViolation);
    CHECK(bad.unsupported_claim_count == 1);
    CHECK(respond(FinalAnswer{{{{1, "frequency_hz"}, {16e6, "Hz"}}}}).stop == StopReason::AbstentionViolation);
    CHECK(respond(Abstain{{"unrelated"}}).stop == StopReason::AbstentionViolation);
    CHECK(respond(Abstain{}).stop == StopReason::AbstentionViolation);
    test.question.inputs["esr_ohm"] = {40, "Ohm"};
    CHECK(respond(Abstain{{"esr_ohm"}}).stop == StopReason::AbstentionViolation);
    CHECK(respond(FinalAnswer{{{{1, "frequency_hz"}, {16e6, "Hz"}}}}).stop == StopReason::Verified);
    CHECK(respond(FinalAnswer{}).stop == StopReason::InvalidModelStep);
}

TEST_CASE("A missing calculator argument remains required even if the host omitted it", "[ai_reasoning]") {
    auto q = inputs();
    q.required_inputs.clear();
    q.inputs.erase("er");
    auto check = [&](ToolCall call, ModelStep reply) {
        return run(q, tools(), [&](const Question&, const History& h) -> ModelStep {
            if (h.empty()) return ToolCalls{call, sim};
            if (h.front().observation.detail != "er") return ToolCalls{};
            return reply;
        });
    };
    auto valid_but_unrelated = FinalAnswer{{{{2, "measured_z"}, {49.8, "Ohm"}}}};
    auto failed = check(line, valid_but_unrelated);
    CHECK(failed.stop == StopReason::AbstentionViolation);
    CHECK(failed.missing_inputs == std::vector<std::string>{"er"});
    CHECK(failed.unsupported_claim_count == 0);
    auto omitted = line;
    omitted.args.erase("er");
    CHECK(check(omitted, valid_but_unrelated).stop == StopReason::AbstentionViolation);
    CHECK(check(omitted, Abstain{{"er"}}).stop == StopReason::Abstained);
    CHECK(check(omitted, Abstain{{"esr_ohm"}}).stop == StopReason::AbstentionViolation);
    auto f = tools();
    f.board.front().facts.numbers["er"] = {4, "1"};
    auto recovered = run(q, f, [&](const Question&, const History& h) -> ModelStep {
        if (h.empty()) return ToolCalls{omitted};
        if (h.size() == 1) return ToolCalls{net};
        if (h.size() == 2) {
            auto retry = line;
            retry.args["er"] = EvidenceRef{2, "er"};
            return ToolCalls{retry};
        }
        return FinalAnswer{{{{3, "z0"}, h.back().observation.facts.numbers.at("z0")}}};
    });
    CHECK(recovered.stop == StopReason::Verified);
}

TEST_CASE("Repeated calls, oversized batches and exhausted steps halt deterministically", "[ai_reasoning]") {
    auto repeat = [](const Question&, const History&) -> ModelStep { return ToolCalls{net}; };
    auto t = run({}, tools(), repeat);
    CHECK(t.stop == StopReason::DuplicateToolLoop);
    CHECK(t.records.size() == 1);
    auto zero = run({}, {}, [](auto&, const History& h) -> ModelStep {
        if (h.empty()) return ToolCalls{{"bad", {{"b", -0.0}, {"a", "same"}}}};
        return ToolCalls{{"bad", {{"a", "same"}, {"b", 0.0}}}};
    });
    CHECK(zero.stop == StopReason::DuplicateToolLoop);
    Budgets b;
    b.max_steps = b.max_total_tool_calls = 1000;
    auto capped = run({}, {}, [](auto&, const History& h) -> ModelStep {
        return ToolCalls{{std::to_string(h.size()), {}}};
    }, b);
    CHECK(capped.stop == StopReason::StepBudgetExhausted);
    CHECK(capped.steps == 12);
    b.max_steps = 1;
    CHECK(run({}, tools(), repeat, b).stop == StopReason::StepBudgetExhausted);
    b.max_steps = 6;
    b.max_tool_calls_per_step = 1;
    CHECK(run(inputs(), tools(), chain, b).stop == StopReason::CallBudgetExhausted);
    b.max_tool_calls_per_step = 2;
    b.max_total_tool_calls = 2;
    CHECK(run(inputs(), tools(), chain, b).records.size() == 1);
    CHECK(run({}, {}, {}).stop == StopReason::InvalidModelStep);
    CHECK(run({}, {}, [](auto&, auto&) { return ToolCalls{}; }).stop == StopReason::InvalidModelStep);
    t = run({}, {}, [](auto&, const History& h) -> ModelStep {
        if (h.empty()) return ToolCalls{{"unknown", {}}, {"bad", {{"x", nan_value}}}};
        return FinalAnswer{{{{1, "fake"}, {1, "V"}}}};
    });
    REQUIRE(t.records.size() == 2);
    CHECK(t.records[0].observation.error == ToolError::UnknownTool);
    CHECK(t.records[1].observation.error == ToolError::NonFinite);
    CHECK(t.unsupported_claim_count == 1);
    parse(trace_to_json(t));
}

TEST_CASE("Local facts use exact IDs or unambiguous filters", "[ai_reasoning]") {
    auto f = tools();
    auto query = net;
    query.args.erase("id");
    CHECK(dispatch(query, {}, f).error == ToolError::MissingInput);
    query.args["filter"] = "U1";
    CHECK(dispatch(query, {}, f).facts.fields.at("id") == "SIG");
    f.board.push_back({FactKind::Net, "SIG_B", {}});
    query.args["filter"] = "SIG";
    CHECK(dispatch(query, {}, f).error == ToolError::InvalidArguments);
    query.args["filter"] = "absent";
    CHECK(dispatch(query, {}, f).error == ToolError::NotFound);
    query.args["kind"] = "invalid";
    CHECK(dispatch(query, {}, f).error == ToolError::InvalidArguments);
    for (const auto& [name, kind] : std::map<std::string, FactKind>{
            {"component", FactKind::Component}, {"pin", FactKind::Pin}, {"rule", FactKind::Rule},
            {"drc", FactKind::Drc}, {"erc", FactKind::Erc}}) {
        f.board.push_back({kind, "X", {{}, {{"type", name}}}});
        auto row = dispatch({"query_board_facts", {{"kind", name}, {"id", "X"}}}, {}, f);
        CHECK(row.facts.fields.at("type") == name);
    }
    CHECK(dispatch(bom, {}, {}).error == ToolError::NotFound);
    auto part = dispatch(bom, {}, f).facts;
    CHECK(part.fields.at("package") == "3225");
    CHECK(part.fields.at("datasheet_available") == "false");
    CHECK(part.fields.at("lifecycle") == "active");
    CHECK(part.fields.at("value") == "16 MHz");
    CHECK(part.fields.at("tolerance") == "20 ppm");
    f.bom.at("Y1").parameters["bad"] = {5, ""};
    CHECK(dispatch(bom, {}, f).error == ToolError::InvalidArguments);
}

TEST_CASE("Calculators enforce SI arguments, bounds and provenance", "[ai_reasoning]") {
    auto q = inputs();
    auto calculate = [&](const ToolCall& call) {
        const auto result = dispatch(call, q, {});
        REQUIRE(result.error == ToolError::None);
        return result.facts.numbers;
    };
    auto pair = line;
    pair.args["gap_um"] = 150.0;
    auto z = calculate(pair);
    CHECK(z.at("zdiff").value > z.at("z0").value);
    pair.args["topology"] = "stripline";
    z = calculate(pair);
    CHECK(z.at("zdiff").value < 2 * z.at("z0").value);
    CHECK(z.at("delay").value == Approx(6.67).margin(0.02));
    pair.args["topology"] = "unknown";
    CHECK(dispatch(pair, q, {}).error == ToolError::InvalidArguments);
    q.inputs["er"].value = 0.5;
    pair = line;
    pair.args["er"] = 0.5;
    CHECK(dispatch(pair, q, {}).error == ToolError::OutOfRange);
    CHECK(dispatch(line, q, {}).error == ToolError::InvalidArguments);
    q.inputs.erase("er");
    CHECK(dispatch(line, q, {}).error == ToolError::MissingInput);
    pair.args["er"] = EvidenceRef{1, "er"};
    CHECK(dispatch(pair, q, {}).error == ToolError::MissingInput);
    q.inputs["er"] = {4, "Ohm"};
    CHECK(dispatch(line, q, {}).error == ToolError::InvalidArguments);
    pair.args["er"] = "4";
    CHECK(dispatch(pair, q, {}).error == ToolError::InvalidArguments);
    ToolCall thermal{"calc_thermal_ir", {{"width_um", 200.0}, {"thickness_um", 18.0},
                                        {"length_mm", 50.0}, {"current_a", 0.5}}};
    auto heat = calculate(thermal);
    auto r = heat.at("resistance").value;
    CHECK(r == Approx(0.25).margin(0.02));
    CHECK(heat.at("loss").value == Approx(0.25 * r));
    CHECK(heat.at("drop").value == Approx(0.5 * r));
    CHECK(heat.at("rise").value == Approx(18.39732446));
    q.inputs["current_a"].value = 50;
    thermal.args["current_a"] = 50.0;
    CHECK(dispatch(thermal, q, {}).error == ToolError::OutOfRange);
    q.inputs["current_a"].value = -1;
    thermal.args["current_a"] = -1.0;
    CHECK(dispatch(thermal, q, {}).error == ToolError::OutOfRange);

    const std::string calc = "calc_circuit_formula";
    ToolCall divider{calc, {{"formula", "divider"}, {"top_ohm", 1000.0}, {"bottom_ohm", 1000.0}}};
    CHECK(calculate(divider).at("gain").value == Approx(0.5));
    divider.args["load_ohm"] = 1000.0;
    CHECK(calculate(divider).at("gain").value == Approx(1.0 / 3));
    CHECK(calculate({calc, {{"formula", "lc"}, {"l_h", 1e-5}, {"c_f", 1e-9}}}).at("cutoff").value
          == Approx(1591549.43));
    ToolCall gm{calc, {{"formula", "gm_crit"}, {"esr_ohm", 40.0}, {"frequency_hz", 1e6},
                       {"c0_f", 3e-12}, {"cl_f", 12e-12}}};
    CHECK(calculate(gm).at("gm_crit").value == Approx(1.421223e-6));
    q.inputs.erase("esr_ohm");
    CHECK(dispatch(gm, q, {}).error == ToolError::MissingInput);
    ToolCall buck{calc, {{"formula", "buck"}, {"vin_v", 12.0}, {"vout_v", 3.0},
                         {"l_h", 1e-5}, {"frequency_hz", 1e6}}};
    CHECK(calculate(buck).at("ripple").value == Approx(0.225));
    buck.args["vout_v"] = 12.0;
    q.inputs["vout_v"].value = 12;
    CHECK(dispatch(buck, q, {}).error == ToolError::OutOfRange);
    CHECK(dispatch({calc, {{"formula", "invalid"}}}, q, {}).error == ToolError::InvalidArguments);
}

TEST_CASE("Untrusted calls cannot select a URL, file, option or excessive SPICE budget", "[ai_reasoning]") {
    auto f = tools();
    unsigned calls = 0;
    f.spice = [&](auto&, auto cap) -> std::optional<SpiceResult> {
        ++calls;
        return SpiceResult{cap + 1, {{"v", {1, "V"}}}};
    };
    auto bad = sim;
    bad.args["extra"] = "flag";
    CHECK(dispatch(bad, {}, f).error == ToolError::InvalidArguments);
    bad = sim;
    for (auto id : {"https://example.invalid", "//host", "\\host"}) {
        bad.args["circuit_id"] = id;
        CHECK(dispatch(bad, {}, f).error == ToolError::NetworkDenied);
    }
    for (auto id : {"", "a\n", "../file", "bad;command"}) {
        bad.args["circuit_id"] = id;
        CHECK(dispatch(bad, {}, f).error == ToolError::InvalidArguments);
    }
    bad.args["circuit_id"] = 5.0;
    CHECK(dispatch(bad, {}, f).error == ToolError::InvalidArguments);
    bad = sim;
    for (double steps : {nan_value, infinity, -infinity, -1.0, 1.5, 0.0}) {
        bad.args["steps"] = steps;
        CHECK(dispatch(bad, {}, f).error == (std::isfinite(steps) ? ToolError::InvalidArguments : ToolError::NonFinite));
    }
    bad.args.erase("steps");
    CHECK(dispatch(bad, {}, f).error == ToolError::MissingInput);
    CHECK(dispatch(sim, {}, f, {}, 31).error == ToolError::SpiceBudgetExceeded);
    CHECK(calls == 0);
    CHECK(dispatch(sim, {}, f).error == ToolError::SpiceBudgetExceeded);
    CHECK(calls == 1);
    CHECK(dispatch(sim, {}, {}).error == ToolError::SpiceUnavailable);
    f.spice = [](auto&, auto) -> SpiceResult { throw std::runtime_error("solver"); };
    CHECK(dispatch(sim, {}, f).error == ToolError::SpiceFailed);
    f.spice = [](auto&, auto) { return std::nullopt; };
    CHECK(dispatch(sim, {}, f).error == ToolError::SpiceFailed);
    f.spice = [](auto&, auto) { return SpiceResult{1, {{"v", {infinity, "V"}}}}; };
    CHECK(dispatch(sim, {}, f).error == ToolError::NonFinite);
}

TEST_CASE("Qualification gates each case and preserves deterministic evidence", "[ai_reasoning]") {
    auto filter = filter_case();
    auto crystal = crystal_case();
    auto report = evaluate({filter, crystal}, chain);
    REQUIRE(report.qualification_passed);
    CHECK(report.verified_answer_rate == 1);
    CHECK(report.tool_grounding_rate == 1);
    CHECK(report.refusal_precision == 1);
    CHECK(report.unsupported_claim_count == 0);
    CHECK(report.average_hops == 3);
    auto json = eval_to_json(report);
    CHECK(json == eval_to_json(evaluate({filter, crystal}, chain)));
    CHECK(parse(json).obj_val.at("cases").arr_val.size() == 2);
    CHECK_FALSE(evaluate({}, chain).qualification_passed);
    auto invented = [](const Question& q, const History& h) {
        auto step = chain(q, h);
        if (auto* answer = std::get_if<FinalAnswer>(&step))
            answer->claims.push_back({{4, "measured_z"}, {72.5, "Ohm"}});
        return step;
    };
    auto failed = evaluate({filter, crystal}, invented);
    CHECK_FALSE(failed.qualification_passed);
    CHECK(failed.unsupported_claim_count == 1);
    CHECK(failed.verified_answer_rate == 0);
    CHECK(failed.tool_grounding_rate == 0.5);
    filter.expected_answers.front().quantity.value = 5;
    CHECK_FALSE(evaluate({filter}, chain).qualification_passed);
    filter.expected_sequence.pop_back();
    CHECK_FALSE(evaluate({filter}, chain).cases[0].tools_matched);
    crystal.required_tools.push_back(sim.tool_name);
    CHECK_FALSE(evaluate({crystal}, chain).cases[0].tools_matched);
    crystal.expect_abstention = false;
    CHECK(evaluate({crystal}, chain).refusal_precision == 0);
    filter.fixture.spice = {};
    CHECK_FALSE(evaluate({filter}, chain).cases[0].tools_matched);
}
}  // namespace
