// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr::ai_reasoning {

struct Quantity {
    double value;
    std::string unit;
};
using Measurements = std::map<std::string, Quantity>;
using Fields = std::map<std::string, std::string>;

struct Question {
    std::string text;
    Measurements inputs;  // Trusted literals keyed by argument name.
    Fields required_inputs;  // Evidence name -> required unit, even if the model skips the tool.
};

struct EvidenceRef {
    std::size_t tool_call_id;  // One-based, assigned by the loop.
    std::string evidence_ref;
};

enum class Tool { BoardFacts, Impedance, ThermalIR, Formula, Spice, Inventory, Spatial };
struct ToolSpec {
    Tool tool;
    std::string_view name;
};
inline constexpr std::array<ToolSpec, 11> tool_registry{{
    {Tool::BoardFacts, "query_board_facts"},
    {Tool::Impedance, "calc_stackup_impedance"},
    {Tool::ThermalIR, "calc_thermal_ir"},
    {Tool::Formula, "calc_circuit_formula"},
    {Tool::Spice, "run_spice_check"},
    {Tool::Inventory, "query_bom_inventory"},
    {Tool::Spatial, "measure_switching_loop_area"},
    {Tool::Spatial, "find_return_path_splits"},
    {Tool::Spatial, "inspect_pad_fanout"},
    {Tool::Spatial, "explain_unrouted_bottleneck"},
    {Tool::Spatial, "extract_subcircuit_spice_slice"}
}};

// A literal must match a question input exactly. Use an EvidenceRef to feed
// an earlier result into a calculation. Step counts are control parameters.
using Argument = std::variant<double, std::string, EvidenceRef>;
struct ToolCall {
    std::string tool_name;
    std::map<std::string, Argument> args;
};

enum class FactKind { Component, Net, Pin, Rule, Drc, Erc };
struct Facts {
    Measurements numbers;
    Fields fields;
};
struct BoardFact {
    FactKind kind;
    std::string id;
    Facts facts;
};
struct BomPart {
    std::string value, tolerance, package, lifecycle;
    bool datasheet_available;
    Measurements parameters;
};
struct SpiceResult {
    std::size_t steps_used;
    Measurements numbers;
};
struct ToolFixture {
    std::vector<BoardFact> board;
    std::map<std::string, BomPart> bom;
    // Trusted offline adapter. Resolve only host-owned circuit IDs, honour
    // the step cap and return nullopt for a failed or unconverged solve.
    std::function<std::optional<SpiceResult>(const std::string&, std::size_t)> spice;
    // Inputs belong to the selected board revision. Models can choose a tool, never a path.
    std::function<Facts(std::string_view)> spatial{};
};

enum class ToolError {
    None, UnknownTool, InvalidArguments, NonFinite, NetworkDenied, MissingInput,
    NotFound, OutOfRange, SpiceUnavailable, SpiceFailed, SpiceBudgetExceeded
};
struct Observation {
    ToolError error = ToolError::None;
    std::string detail;
    Facts facts;
    std::string missing_unit{};  // For a missing numerical argument named by detail.
};
struct Record {
    std::size_t step, tool_call_id;
    ToolCall call;
    Observation observation;
};

// query_board_facts(kind, id and/or filter), query_bom_inventory(id),
// run_spice_check(circuit_id, steps), calc_stackup_impedance(topology,
// width_um, height_um, thickness_um, er, optional gap_um), calc_thermal_ir
// (width_um, thickness_um, length_mm, current_a), calc_circuit_formula
// (formula = rc, lc, divider, gm_crit or buck, with SI arguments).
// rc(r_ohm, c_f[, load_ohm]), lc(l_h, c_f), divider(top_ohm, bottom_ohm[, load_ohm]),
// gm_crit(esr_ohm, frequency_hz, c0_f, cl_f), buck(vin_v, vout_v, l_h, frequency_hz).
// Units are Ohm, F, H, Hz, V, A, um, mm and 1 for dimensionless values.
// A stripline is symmetric. Thermal estimates assume an outer trace at 25 C.
Observation dispatch(const ToolCall&, const Question&, const ToolFixture&,
                     const std::vector<Record>& history = {}, std::size_t max_spice_steps = 1000);

// No free-form answer channel. The host renders only verified claims.
struct Claim {
    EvidenceRef source;
    Quantity quantity;
};
struct FinalAnswer { std::vector<Claim> claims; };
struct Abstain { std::vector<std::string> missing_inputs; };
using ToolCalls = std::vector<ToolCall>;
using ModelStep = std::variant<ToolCalls, FinalAnswer, Abstain>;
using ModelStepCallback = std::function<ModelStep(const Question&, const std::vector<Record>&)>;

inline constexpr std::size_t hard_step_limit = 12;
struct Budgets {
    std::size_t max_steps = 6;
    std::size_t max_tool_calls_per_step = 4;
    std::size_t max_total_tool_calls = 12;
    std::size_t max_spice_steps = 1000;  // Per invocation.
    double relative_tolerance = 0.01;
};
enum class StopReason {
    StepBudgetExhausted, CallBudgetExhausted, DuplicateToolLoop, InvalidModelStep,
    InvalidBudget, UnsupportedNumericClaim, AbstentionViolation, Verified, Abstained
};
struct Trace {
    Question question;
    Budgets budgets;
    std::size_t steps = 0;
    std::vector<Record> records;
    StopReason stop = StopReason::StepBudgetExhausted;
    std::vector<Claim> claims;  // Audit only unless stop == Verified.
    std::size_t unsupported_claim_count = 0;
    std::vector<std::string> missing_inputs;
};
Trace run(const Question&, const ToolFixture&, const ModelStepCallback&, Budgets = {});
std::string trace_to_json(const Trace&);

struct ExpectedAnswer {
    std::string evidence_ref;
    Quantity quantity;
    double relative_tolerance = 0.01;
};
struct MultiHopEvalCase {
    Question question;
    ToolFixture fixture;
    std::vector<std::string> expected_sequence;  // Exact if present.
    std::vector<std::string> required_tools;     // Minimum successful calls, in any order.
    std::vector<ExpectedAnswer> expected_answers;
    bool expect_abstention = false;
};
struct CaseResult {
    Trace trace;
    bool tools_matched, passed;
};
struct EvalReport {
    std::vector<CaseResult> cases;
    // Passed answerable cases / answerable cases, grounded terminal responses
    // with matching tools / cases, expected refusals / refusals. A rate with
    // no opportunities is 1 for a nonempty suite. Empty suites fail.
    double verified_answer_rate = 0, tool_grounding_rate = 0, refusal_precision = 0;
    std::size_t unsupported_claim_count = 0;
    double average_hops = 0;  // Model turns including the terminal answer.
    bool qualification_passed = false;
};
EvalReport evaluate(const std::vector<MultiHopEvalCase>&, const ModelStepCallback&, Budgets = {});
std::string eval_to_json(const EvalReport&);

}  // namespace kr::ai_reasoning
