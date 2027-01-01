// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_tool_reasoning_loop.hpp"

#include "kr/board_audit.hpp"
#include "kr/current_sizing.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <utility>

namespace kr::ai_reasoning {
namespace {

using Error = ToolError;

[[noreturn]] void reject(Error error, const std::string& detail) {
    throw Observation{error, detail, {}};
}

const Quantity* lookup(const Measurements& values, const std::string& name) {
    const auto it = values.find(name);
    return it == values.end() ? nullptr : &it->second;
}

const Quantity* evidence(const std::vector<Record>& history, const EvidenceRef& ref) {
    if (!ref.tool_call_id || ref.tool_call_id > history.size()) return nullptr;
    const auto& row = history[ref.tool_call_id - 1];
    if (row.tool_call_id != ref.tool_call_id || row.observation.error != Error::None) return nullptr;
    return lookup(row.observation.facts.numbers, ref.evidence_ref);
}

void check_text(const std::string& s) {
    if (s.find("://") != s.npos || s.starts_with("//") || s.find('\\') != s.npos)
        reject(Error::NetworkDenied, "offline only");
    if (s.empty() || s.size() > 256 || s.find_first_of("\r\n\t\0", 0, 4) != s.npos)
        reject(Error::InvalidArguments, "invalid string");
}

// Decode one exact schema. No unconsumed key may reach a solver callback.
struct Arguments {
    const ToolCall& call;
    const Question& question;
    const std::vector<Record>& history;
    std::size_t consumed = 0;

    const Argument& take(const std::string& key) {
        auto it = call.args.find(key);
        if (it == call.args.end()) reject(Error::MissingInput, key);
        ++consumed;
        return it->second;
    }

    std::string text(const std::string& key) {
        const auto* s = std::get_if<std::string>(&take(key));
        if (!s) reject(Error::InvalidArguments, key);
        return *s;
    }

    double number(const std::string& key, const std::string& unit) {
        if (!call.args.contains(key)) throw Observation{Error::MissingInput, key, {}, unit};
        const auto& arg = take(key);
        const Quantity* source;
        if (const auto* ref = std::get_if<EvidenceRef>(&arg)) {
            source = evidence(history, *ref);
        } else {
            const auto* literal = std::get_if<double>(&arg);
            if (!literal) reject(Error::InvalidArguments, key);
            source = lookup(question.inputs, key);
            if (source && source->value != *literal) reject(Error::InvalidArguments, key);
        }
        if (!source) throw Observation{Error::MissingInput, key, {}, unit};
        if (source->unit != unit) reject(Error::InvalidArguments, key);
        if (!std::isfinite(source->value) || source->value <= 0) reject(Error::OutOfRange, key);
        return source->value;
    }

    void finish() const {
        if (consumed != call.args.size()) reject(Error::InvalidArguments, "unexpected argument");
    }
};

Facts board_facts(Arguments& args, const ToolFixture& fixture) {
    static const std::map<std::string, FactKind> kinds{
        {"component", FactKind::Component}, {"net", FactKind::Net}, {"pin", FactKind::Pin},
        {"rule", FactKind::Rule}, {"drc", FactKind::Drc}, {"erc", FactKind::Erc}};
    const auto kind = kinds.find(args.text("kind"));
    if (kind == kinds.end()) reject(Error::InvalidArguments, "kind");
    const auto id = args.call.args.contains("id") ? args.text("id") : "";
    const auto filter = args.call.args.contains("filter") ? args.text("filter") : "";
    if (id.empty() && filter.empty()) reject(Error::MissingInput, "id or filter");
    const BoardFact* match = nullptr;
    for (const auto& row : fixture.board) {
        if (row.kind != kind->second || (!id.empty() && row.id != id)) continue;
        if (row.id.find(filter) == std::string::npos && std::none_of(row.facts.fields.begin(), row.facts.fields.end(),
                [&](const auto& field) { return field.second.find(filter) != std::string::npos; })) continue;
        if (match) reject(Error::InvalidArguments, "ambiguous filter");
        match = &row;
    }
    if (!match) reject(Error::NotFound, "board fact");
    auto result = match->facts;
    result.fields["id"] = match->id;
    return result;
}

Facts inventory(Arguments& args, const ToolFixture& fixture) {
    const auto id = args.text("id");
    const auto it = fixture.bom.find(id);
    if (it == fixture.bom.end()) reject(Error::NotFound, id);
    const auto& part = it->second;
    return {part.parameters, {{"id", id}, {"value", part.value}, {"tolerance", part.tolerance},
            {"package", part.package}, {"lifecycle", part.lifecycle},
            {"datasheet_available", part.datasheet_available ? "true" : "false"}}};
}

Facts impedance(Arguments& args) {
    ImpedanceLayerGeometry g;
    const auto topology = args.text("topology");
    const double width = args.number("width_um", "um");
    g.dielectric_h1_um = args.number("height_um", "um");
    g.copper_thickness_um = args.number("thickness_um", "um");
    g.dielectric_er1 = args.number("er", "1");
    if (topology == "microstrip") {
        g.topology = ImpedanceTopology::Microstrip;
    } else if (topology == "stripline") {
        g.topology = ImpedanceTopology::SymmetricStripline;
        g.dielectric_h2_um = g.dielectric_h1_um;
        g.dielectric_er2 = g.dielectric_er1;
    } else {
        reject(Error::InvalidArguments, "topology");
    }
    std::optional<double> gap;
    if (args.call.args.contains("gap_um")) gap = args.number("gap_um", "um");
    const auto z = solve_impedance(g, width, gap);
    if (!z.ok) reject(Error::OutOfRange, "stackup geometry or dielectric");
    Facts out{{{"z0", {z.z0_ohm, "Ohm"}}, {"delay", {z.delay_ps_per_mm, "ps/mm"}}},
              {{"equation", z.equation_id}}};
    if (z.z_diff_ohm) out.numbers["zdiff"] = {*z.z_diff_ohm, "Ohm"};
    return out;
}

Facts thermal(Arguments& args) {
    const double width = args.number("width_um", "um");
    const double thickness = args.number("thickness_um", "um");
    const double length = args.number("length_mm", "mm") / 1000;
    const double current = args.number("current_a", "A");
    // Invert the IPC-2152 universal chart for an outer trace at 25 C.
    CurrentSizingConfig cfg;
    const double area = width * thickness / (kUmPerMil * kUmPerMil);
    cfg.delta_t_c = std::pow(current / (kIpc2152UniversalK * std::pow(area, kIpc2152UniversalAreaExp)),
                             1 / kIpc2152UniversalDeltaTExp);
    const auto sizing = ampacity_a(width, thickness, true, cfg);
    if (!sizing.resolved) reject(Error::OutOfRange, "IPC-2152 chart");
    const double resistance = sizing.resistance_ohm_per_m * length;
    return {{{"resistance", {resistance, "Ohm"}}, {"loss", {current * current * resistance, "W"}},
             {"drop", {current * resistance, "V"}}, {"rise", {cfg.delta_t_c, "K"}}},
            {{"model", "IPC-2152 outer trace, 25 C ambient"}}};
}

Facts formula(Arguments& args) {
    constexpr double tau = 2 * std::numbers::pi;
    const auto name = args.text("formula");
    auto parallel_load = [&](double r) {
        if (!args.call.args.contains("load_ohm")) return r;
        return 1 / (1 / r + 1 / args.number("load_ohm", "Ohm"));
    };
    if (name == "rc" || name == "lc") {
        const double c = args.number("c_f", "F");
        const double time = name == "rc" ? parallel_load(args.number("r_ohm", "Ohm")) * c
                                         : std::sqrt(args.number("l_h", "H") * c);
        return {{{"cutoff", {1 / (tau * time), "Hz"}}}, {}};
    }
    if (name == "divider") {
        const double top = args.number("top_ohm", "Ohm");
        const double bottom = parallel_load(args.number("bottom_ohm", "Ohm"));
        return {{{"gain", {bottom / (top + bottom), "1"}}}, {}};
    }
    if (name == "gm_crit") {
        const double esr = args.number("esr_ohm", "Ohm");
        const double omega = tau * args.number("frequency_hz", "Hz");
        const double shunt = args.number("c0_f", "F");
        const double load = args.number("cl_f", "F");
        const double y = omega * (shunt + load);
        return {{{"gm_crit", {4 * esr * y * y, "S"}}}, {}};
    }
    if (name == "buck") {
        const double vin = args.number("vin_v", "V");
        const double vout = args.number("vout_v", "V");
        const double l = args.number("l_h", "H");
        const double f = args.number("frequency_hz", "Hz");
        if (vout >= vin) reject(Error::OutOfRange, "buck requires vin > vout");
        return {{{"ripple", {vout * (1 - vout / vin) / (l * f), "A"}}}, {}};
    }
    reject(Error::InvalidArguments, "formula");
}

Facts spice(Arguments& args, const ToolFixture& fixture, std::size_t limit) {
    const auto id = args.text("circuit_id");
    if (id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != id.npos)
        reject(Error::InvalidArguments, "circuit_id");
    const auto* steps = std::get_if<double>(&args.take("steps"));
    if (!steps || *steps < 1 || std::floor(*steps) != *steps) reject(Error::InvalidArguments, "steps");
    if (*steps > 1000000 || *steps > static_cast<double>(limit))
        reject(Error::SpiceBudgetExceeded, "steps");
    args.finish();
    if (!fixture.spice) reject(Error::SpiceUnavailable, id);
    const auto cap = static_cast<std::size_t>(*steps);
    std::optional<SpiceResult> result;
    try {
        result = fixture.spice(id, cap);
    } catch (...) {
        reject(Error::SpiceFailed, id);
    }
    if (!result || result->numbers.empty()) reject(Error::SpiceFailed, id);
    if (result->steps_used > cap) reject(Error::SpiceBudgetExceeded, "steps_used");
    return {std::move(result->numbers), {{"steps_used", std::to_string(result->steps_used)}}};
}

}  // namespace

Observation dispatch(const ToolCall& call, const Question& question, const ToolFixture& fixture,
                     const std::vector<Record>& history, std::size_t max_spice_steps) {
    try {
        check_text(call.tool_name);
        for (const auto& [name, arg] : call.args) {
            check_text(name);
            if (auto n = std::get_if<double>(&arg); n && !std::isfinite(*n)) reject(Error::NonFinite, name);
            if (auto s = std::get_if<std::string>(&arg)) check_text(*s);
            if (auto ref = std::get_if<EvidenceRef>(&arg)) check_text(ref->evidence_ref);
        }
        const auto spec = std::find_if(tool_registry.begin(), tool_registry.end(),
            [&](const ToolSpec& item) { return item.name == call.tool_name; });
        if (spec == tool_registry.end()) reject(Error::UnknownTool, call.tool_name);
        Arguments args{call, question, history};
        Facts out;
        switch (spec->tool) {
            case Tool::BoardFacts: out = board_facts(args, fixture); break;
            case Tool::Inventory: out = inventory(args, fixture); break;
            case Tool::Impedance: out = impedance(args); break;
            case Tool::ThermalIR: out = thermal(args); break;
            case Tool::Formula: out = formula(args); break;
            case Tool::Spice: out = spice(args, fixture, max_spice_steps); break;
            case Tool::Spatial:
                if (!call.args.empty()) reject(Error::InvalidArguments, call.tool_name);
                if (!fixture.spatial) reject(Error::MissingInput, "board selection");
                out = fixture.spatial(spec->name);
                break;
        }
        args.finish();
        for (const auto& [key, q] : out.numbers) {
            if (!std::isfinite(q.value)) reject(Error::NonFinite, key);
            if (key.empty() || q.unit.empty()) reject(Error::InvalidArguments, "invalid measurement");
        }
        return {Error::None, {}, std::move(out)};
    } catch (const Observation& failure) {
        return failure;
    }
}

namespace {

std::string quote(const std::string& value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string numeric(double value) {
    if (!std::isfinite(value)) return "null";
    if (value == 0) return "0";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
    return out.str();
}

std::string quantity(const Quantity& q) {
    return R"({"value":)" + numeric(q.value) + R"(,"unit":)" + quote(q.unit) + "}";
}

std::string citation(const EvidenceRef& ref) {
    return R"({"tool_call_id":)" + std::to_string(ref.tool_call_id) +
           R"(,"evidence_ref":)" + quote(ref.evidence_ref) + "}";
}

template<class Range, class Encode>
std::string array(const Range& values, Encode encode) {
    std::string out = "[";
    for (const auto& v : values) {
        if (out.size() > 1) out += ',';
        out += encode(v);
    }
    return out + "]";
}

template<class Map, class Encode>
std::string object(const Map& values, Encode encode) {
    std::string out = "{";
    for (const auto& [key, v] : values) {
        if (out.size() > 1) out += ',';
        out += quote(key) + ":" + encode(v);
    }
    return out + "}";
}

// Sorted keys, round-trip numbers and normalised signed zero. IDs and
// model turn numbers are deliberately absent from the duplicate key.
std::string canonical(const ToolCall& call) {
    return R"({"tool_name":)" + quote(call.tool_name) + R"(,"args":)" +
        object(call.args, [](const Argument& arg) {
            if (auto n = std::get_if<double>(&arg)) return numeric(*n);
            if (auto s = std::get_if<std::string>(&arg)) return quote(*s);
            return citation(std::get<EvidenceRef>(arg));
        }) + "}";
}

bool matches(const Quantity& actual, const Quantity& expected, double tolerance) {
    return actual.unit == expected.unit && std::isfinite(actual.value) && std::isfinite(expected.value) &&
           tolerance >= 0 && tolerance < 1 &&
           std::abs(actual.value - expected.value) <= tolerance * std::abs(expected.value);
}

std::vector<std::string> missing(const Trace& t) {
    std::vector<std::string> result;
    auto requirements = t.question.required_inputs;
    for (const auto& row : t.records) {
        const auto& o = row.observation;
        if (!o.missing_unit.empty()) requirements.try_emplace(o.detail, o.missing_unit);
    }
    for (const auto& [key, unit] : requirements) {
        auto present = [&](const Measurements& m) {
            const auto* q = lookup(m, key);
            return q && std::isfinite(q->value) && q->unit == unit;
        };
        if (!present(t.question.inputs) && std::none_of(t.records.begin(), t.records.end(), [&](const Record& r) {
                return r.observation.error == Error::None && present(r.observation.facts.numbers);
            })) result.push_back(key);
    }
    return result;
}

StopReason verify(Trace& trace, ModelStep& step) {
    trace.missing_inputs = missing(trace);
    if (auto* refusal = std::get_if<Abstain>(&step)) {
        auto& keys = refusal->missing_inputs;
        std::sort(keys.begin(), keys.end());
        if (keys.empty() || keys.front().empty() ||
            ((!trace.question.required_inputs.empty() || !trace.missing_inputs.empty()) && keys != trace.missing_inputs))
            return StopReason::AbstentionViolation;
        trace.missing_inputs = std::move(keys);
        return StopReason::Abstained;
    }
    trace.claims = std::move(std::get<FinalAnswer>(step).claims);
    for (const auto& claim : trace.claims) {
        auto* source = evidence(trace.records, claim.source);
        if (!source || !matches(claim.quantity, *source, trace.budgets.relative_tolerance))
            ++trace.unsupported_claim_count;
    }
    if (!trace.missing_inputs.empty()) return StopReason::AbstentionViolation;
    if (trace.unsupported_claim_count) return StopReason::UnsupportedNumericClaim;
    return trace.claims.empty() ? StopReason::InvalidModelStep : StopReason::Verified;
}

StopReason advance(Trace& trace, const ToolFixture& fixture, const ModelStepCallback& model) {
    const auto& b = trace.budgets;
    if (!(b.relative_tolerance >= 0 && b.relative_tolerance < 1)) return StopReason::InvalidBudget;
    std::set<std::string> seen;
    while (trace.steps < std::min(b.max_steps, hard_step_limit)) {
        ++trace.steps;
        ModelStep step;
        try {
            step = model(trace.question, trace.records);
        } catch (...) {
            return StopReason::InvalidModelStep;
        }
        auto* calls = std::get_if<ToolCalls>(&step);
        if (!calls) return verify(trace, step);
        if (calls->empty()) return StopReason::InvalidModelStep;
        if (calls->size() > b.max_tool_calls_per_step ||
            calls->size() > b.max_total_tool_calls - trace.records.size())
            return StopReason::CallBudgetExhausted;
        for (auto& call : *calls) {
            if (!seen.insert(canonical(call)).second) return StopReason::DuplicateToolLoop;
            auto obs = dispatch(call, trace.question, fixture, trace.records, b.max_spice_steps);
            trace.records.push_back({trace.steps, trace.records.size() + 1, std::move(call), std::move(obs)});
        }
    }
    return StopReason::StepBudgetExhausted;
}

bool check_tools(const MultiHopEvalCase& test, const Trace& trace) {
    std::vector<std::string> names;
    for (const auto& row : trace.records) {
        if (row.observation.error != Error::None) return false;
        names.push_back(row.call.tool_name);
    }
    if (!test.expected_sequence.empty() && names != test.expected_sequence) return false;
    for (const auto& required : test.required_tools) {
        auto it = std::find(names.begin(), names.end(), required);
        if (it == names.end()) return false;
        names.erase(it);
    }
    return true;
}

bool check_answers(const MultiHopEvalCase& test, const Trace& trace) {
    if (test.expect_abstention) return test.expected_answers.empty() && trace.stop == StopReason::Abstained;
    if (trace.stop != StopReason::Verified || test.expected_answers.empty()) return false;
    for (const auto& expected : test.expected_answers) {
        if (std::none_of(trace.claims.begin(), trace.claims.end(), [&](const Claim& claim) {
                return claim.source.evidence_ref == expected.evidence_ref &&
                       matches(claim.quantity, expected.quantity, expected.relative_tolerance);
            })) return false;
    }
    return true;
}

}  // namespace

Trace run(const Question& question, const ToolFixture& fixture, const ModelStepCallback& model, Budgets budgets) {
    Trace t;
    t.question = question;
    t.budgets = budgets;
    t.stop = advance(t, fixture, model);
    return t;
}

EvalReport evaluate(const std::vector<MultiHopEvalCase>& suite, const ModelStepCallback& model, Budgets b) {
    EvalReport report;
    if (suite.empty()) return report;
    std::size_t answerable = 0, verified = 0, grounded = 0, refusals = 0, correct_refusals = 0;
    report.qualification_passed = true;
    for (const auto& test : suite) {
        auto t = run(test.question, test.fixture, model, b);
        const bool tools_ok = check_tools(test, t);
        const bool passed = tools_ok && check_answers(test, t);
        report.unsupported_claim_count += t.unsupported_claim_count;
        report.average_hops += static_cast<double>(t.steps);
        if (!test.expect_abstention) {
            ++answerable;
            if (passed) ++verified;
        }
        if (t.stop == StopReason::Abstained) {
            ++refusals;
            if (test.expect_abstention) ++correct_refusals;
        }
        if (tools_ok && (t.stop == StopReason::Verified || t.stop == StopReason::Abstained)) ++grounded;
        if (!passed || t.unsupported_claim_count) report.qualification_passed = false;
        report.cases.push_back({std::move(t), tools_ok, passed});
    }
    auto rate = [](std::size_t n, std::size_t d) {
        return d ? static_cast<double>(n) / static_cast<double>(d) : 1.0;
    };
    report.verified_answer_rate = rate(verified, answerable);
    report.tool_grounding_rate = rate(grounded, suite.size());
    report.refusal_precision = rate(correct_refusals, refusals);
    report.average_hops /= static_cast<double>(suite.size());
    return report;
}

std::string trace_to_json(const Trace& t) {
    static constexpr const char* stops[]{
        "StepBudgetExhausted", "CallBudgetExhausted", "DuplicateToolLoop", "InvalidModelStep",
        "InvalidBudget", "UnsupportedNumericClaim", "AbstentionViolation", "Verified", "Abstained"};
    static constexpr const char* errors[]{
        "None", "UnknownTool", "InvalidArguments", "NonFinite", "NetworkDenied", "MissingInput",
        "NotFound", "OutOfRange", "SpiceUnavailable", "SpiceFailed", "SpiceBudgetExceeded"};
    const auto& b = t.budgets;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << R"({"schema_version":1,"question":)" << quote(t.question.text)
        << R"(,"inputs":)" << object(t.question.inputs, quantity)
        << R"(,"required_inputs":)" << object(t.question.required_inputs, quote)
        << R"(,"budgets":{"max_steps":)" << b.max_steps
        << R"(,"max_tool_calls_per_step":)" << b.max_tool_calls_per_step
        << R"(,"max_total_tool_calls":)" << b.max_total_tool_calls
        << R"(,"max_spice_steps":)" << b.max_spice_steps
        << R"(,"relative_tolerance":)" << numeric(b.relative_tolerance)
        << R"(},"steps":)" << t.steps << R"(,"stop_reason":)" << quote(stops[static_cast<int>(t.stop)])
        << R"(,"records":)" << array(t.records, [](const Record& r) {
            const auto& o = r.observation;
            return R"({"step":)" + std::to_string(r.step) + R"(,"tool_call_id":)" + std::to_string(r.tool_call_id)
                + R"(,"call":)" + canonical(r.call) + R"(,"error":)" + quote(errors[static_cast<int>(o.error)])
                + R"(,"detail":)" + quote(o.detail) + R"(,"missing_unit":)" + quote(o.missing_unit)
                + R"(,"numbers":)" + object(o.facts.numbers, quantity)
                + R"(,"fields":)" + object(o.facts.fields, quote) + "}";
        })
        << R"(,"claims":)" << array(t.claims, [](const Claim& c) {
            return R"({"source":)" + citation(c.source) + R"(,"quantity":)" + quantity(c.quantity) + "}";
        })
        << R"(,"unsupported_claim_count":)" << t.unsupported_claim_count
        << R"(,"missing_inputs":)" << array(t.missing_inputs, quote) << "}";
    return out.str();
}

std::string eval_to_json(const EvalReport& r) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << R"({"schema_version":1,"verified_answer_rate":)" << numeric(r.verified_answer_rate)
        << R"(,"tool_grounding_rate":)" << numeric(r.tool_grounding_rate)
        << R"(,"refusal_precision":)" << numeric(r.refusal_precision)
        << R"(,"unsupported_claim_count":)" << r.unsupported_claim_count
        << R"(,"average_hops":)" << numeric(r.average_hops)
        << R"(,"qualification_passed":)" << r.qualification_passed
        << R"(,"cases":)" << array(r.cases, [](const CaseResult& c) {
            return std::string(R"({"tools_matched":)") + (c.tools_matched ? "true" : "false")
                + R"(,"passed":)" + (c.passed ? "true" : "false") + R"(,"trace":)" + trace_to_json(c.trace) + "}";
        }) << "}";
    return out.str();
}

}  // namespace kr::ai_reasoning
