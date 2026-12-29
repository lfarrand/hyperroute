// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/fmeda_safety.hpp"

#include "kr/input_sha256.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string_view>

namespace kr {
namespace {

constexpr std::array modes{"open", "short", "drift", "stuck_high", "stuck_low", "parametric"};
constexpr std::array faults{"unknown", "Safe", "SPF", "RF", "MPF_L", "MPF_D", "MPF_P"};
constexpr std::array sources{"unknown", "IEC TR 62380", "SN 29500", "supplier"};
constexpr std::array asils{"B", "C", "D"};

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool present(const std::string& s) {
    return s.find_first_not_of(" \t\r\n") != std::string::npos;
}

bool digest(const std::string& s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}

bool unit(double x) {
    return x >= 0 && x <= 1;
}

void distribution(double sum) {
    require(sum >= 1.0 - 1e-6 && sum <= 1.0 + 1e-6, "Fractions must sum to one");
}

double acceleration(const FmedaTemperature& profile) {
    constexpr double boltzmann_ev_k = 8.617333262145e-5;
    const auto kelvin = [](double c) {
        require(std::isfinite(c) && c > -273.15, "Invalid mission temperature");
        return c + 273.15;
    };
    const double ref = kelvin(profile.reference_c);
    require(nonnegative(profile.activation_ev), "Invalid activation energy");
    double sum = 0, factor = 0;
    for (const auto& [c, fraction] : profile.time_fraction_by_c) {
        require(unit(fraction), "Invalid mission fraction");
        sum += fraction;
        factor += fraction * std::exp(profile.activation_ev / boltzmann_ev_k * (1 / ref - 1 / kelvin(c)));
    }
    distribution(sum);
    require(std::isfinite(factor) && factor > 0, "Invalid acceleration factor");
    return factor;
}

void validate(const FmedaInput& in) {
    require(nonnegative(in.lifetime_h) && in.lifetime_h > 0 && nonnegative(in.proximity_mm),
            "Invalid lifetime or proximity");
    require(!in.goals.empty() && !in.bom.empty(), "Expected safety goals and a safety BOM");
    for (const auto& [name, goal] : in.goals) {
        require(present(name) && static_cast<unsigned>(goal.asil) < asils.size() &&
                goal.sil >= 1 && goal.sil <= 4 && goal.hft >= 0 && goal.hft <= 2, "Invalid goal");
    }
    for (const auto& [ref, part] : in.bom) {
        require(present(ref), "Missing reference");
        require((!part.x_mm || std::isfinite(*part.x_mm)) && (!part.y_mm || std::isfinite(*part.y_mm)),
                "Invalid placement");
    }
    for (const auto& [ref, model] : in.models) {
        require(in.bom.contains(ref), "Model outside safety BOM");
        require(static_cast<unsigned>(model.source) < sources.size() &&
                (!model.lambda_fit || nonnegative(*model.lambda_fit)), "Invalid FIT or source");
        double sum = 0;
        for (const auto& [mode, split] : model.modes) {
            require(static_cast<unsigned>(mode) < modes.size() && unit(split.fraction), "Invalid mode split");
            sum += split.fraction;
            for (const auto& [name, effect] : split.by_goal) {
                require(in.goals.contains(name) && static_cast<unsigned>(effect.fault) < faults.size(),
                        "Unknown goal or classification");
                if (!effect.diagnostic) continue;
                const auto& d = *effect.diagnostic;
                require((!d.dc_spf || unit(*d.dc_spf)) && (!d.dc_mpf || unit(*d.dc_mpf)) &&
                        nonnegative(d.interval_s) && (!d.measured_s || nonnegative(*d.measured_s)),
                        "Invalid diagnostic coverage or timing");
                if (d.window) {
                    require(split.inject && !d.measured_s && std::isfinite(d.window->low_v) &&
                            std::isfinite(d.window->high_v) && d.window->low_v <= d.window->high_v,
                            "Invalid diagnostic window");
                }
            }
        }
        if (!model.modes.empty()) distribution(sum);
    }
}

std::string provenance(const FmedaInput& in) {
    const auto& r = in.current;
    if (!present(r.variant) || !digest(r.netlist_sha256) || !digest(r.bom_sha256))
        return "missing_or_invalid_revision";
    if (r != in.evidence) return "stale_evidence";
    if (!in.transient_deck.empty() && input_sha256(in.transient_deck) != r.netlist_sha256)
        return "stale_transient_deck";
    return {};
}

struct Trial {
    std::optional<double> ohm;
    TransientRecord trace;
};

Trial inject(PreparedSpice& solver, const std::string& ref, FmedaMode mode, const FmedaSplit& split) {
    require(ref.front() == 'R' || ref.front() == 'r', "Fault injection requires a resistor");
    double value = 0;
    if (mode == FmedaMode::Open) value = 1e12;
    else if (mode == FmedaMode::Short) value = 1e-6;
    else {
        require(mode == FmedaMode::Drift && split.drift_ohm && nonnegative(*split.drift_ohm) &&
                *split.drift_ohm > 0, "Expected a drift resistance");
        value = *split.drift_ohm;
    }
    const SpiceParameter change[]{{ref, value}};
    Trial trial;
    trial.ohm = value;
    solver.run(change, &trial.trace);
    return trial;
}

// Only the first actual out-of-band sample earns credit. A nominal alarm is
// ambiguous, and a truncated run cannot demonstrate a miss.
std::string observe(FmedaRow& row, const TransientRecord& nominal, const Trial& trial) {
    const auto& d = *row.effect.diagnostic;
    if (!present(d.mechanism) || !present(d.signal) || d.interval_s == 0)
        return "missing_diagnostic_evidence";
    if (d.window) {
        const auto& trace = trial.trace;
        if (!trace.volts.contains(d.signal) || trace.start_s != 0 || trace.stop_s < d.interval_s)
            return "missing_probe_or_interval";
        const auto outside = [&](double v) { return v < d.window->low_v || v > d.window->high_v; };
        if (std::ranges::any_of(nominal.volts.at(d.signal), outside)) return "nominal_alarm";
        const auto& values = trace.volts.at(d.signal);
        const auto it = std::ranges::find_if(values, outside);
        if (it != values.end()) row.detection_s = trace.time_s.at(it - values.begin());
    } else {
        if (!d.measured_s) return "missing_detection_time";
        row.detection_s = d.measured_s;
    }
    row.detection = !row.detection_s ? "missed" : *row.detection_s <= d.interval_s ? "detected" : "late";
    return {};
}

void classify(FmedaRow& row, const TransientRecord& nominal, const Trial& trial) {
    const auto& e = row.effect;
    if (!present(e.consequence) || e.fault == FmedaFault::Unknown) {
        row.reason = "missing_effect";
        return;
    }
    row.detection = "unmonitored";
    if (e.diagnostic) {
        row.reason = observe(row, nominal, trial);
        if (!row.reason.empty()) return;
    }
    const double fit = *row.base_fit * *row.acceleration * *row.fraction;
    require(nonnegative(fit) && (fit > 0 || *row.base_fit == 0 || *row.fraction == 0),
            "Mode FIT outside representable range");
    FmedaRates r;
    using Fault = FmedaFault;
    if (e.fault == Fault::Safe) r.safe = fit;
    else if (e.fault == Fault::SinglePointFault) r.spf = fit;
    else if (e.fault == Fault::PerceivedMultiPointFault) r.mpf_p = fit;
    else if (e.fault == Fault::LatentMultiPointFault && !e.diagnostic) r.mpf_l = fit;
    else {
        const bool residual = e.fault == Fault::ResidualFault;
        if (!e.diagnostic || !(residual ? e.diagnostic->dc_spf : e.diagnostic->dc_mpf)) {
            row.reason = "missing_coverage";
            return;
        }
        const double dc = residual ? *e.diagnostic->dc_spf : *e.diagnostic->dc_mpf;
        r.mpf_d = row.detection == "detected" ? fit * dc : 0;
        (residual ? r.rf : r.mpf_l) = fit - r.mpf_d;
    }
    row.rates = r;
}

void worksheet(const FmedaInput& in, FmedaReport& out) {
    const auto revision_error = provenance(in);
    std::optional<PreparedSpice> solver;
    TransientRecord nominal;
    for (const auto& [ref, part] : in.bom) {
        const FmedaModel missing;
        const auto& model = in.models.contains(ref) ? in.models.at(ref) : missing;
        FmedaRow base;
        base.ref = ref;
        base.block = part.block;
        base.base_fit = model.lambda_fit;
        base.acceleration = model.temperature ? acceleration(*model.temperature) : 1.0;
        if (!revision_error.empty()) base.reason = revision_error;
        else if (!present(part.block)) base.reason = "missing_block";
        else if (!model.lambda_fit) base.reason = "missing_fit";
        else if (model.modes.empty()) base.reason = "missing_split";
        else if (!present(model.citation) || model.source == FmedaSource::Unknown) base.reason = "missing_source";

        if (model.modes.empty()) {
            for (const auto& [goal, target] : in.goals) {
                base.goal = goal;
                out.worksheet.push_back(base);
            }
        }
        for (const auto& [mode, split] : model.modes) {
            Trial trial;
            if (split.inject && revision_error.empty() && !in.transient_deck.empty()) {
                if (!solver) {
                    solver.emplace(in.transient_deck);
                    solver->run({}, &nominal);
                }
                trial = inject(*solver, ref, mode, split);
            }
            for (const auto& [goal, target] : in.goals) {
                auto row = base;
                row.goal = goal;
                row.mode = mode;
                row.fraction = split.fraction;
                row.injected_ohm = trial.ohm;
                if (split.by_goal.contains(goal)) row.effect = split.by_goal.at(goal);
                if (row.reason.empty()) {
                    if (split.inject && !trial.ohm) row.reason = "missing_transient_deck";
                    else classify(row, nominal, trial);
                }
                out.worksheet.push_back(std::move(row));
            }
        }
    }
}

void accumulate(FmedaRates& total, const FmedaRates& r) {
    total.safe += r.safe;
    total.spf += r.spf;
    total.rf += r.rf;
    total.mpf_l += r.mpf_l;
    total.mpf_d += r.mpf_d;
    total.mpf_p += r.mpf_p;
    require(nonnegative(total.total()), "Total FIT overflow");
}

void check_layout(FmedaSummary& summary, FmedaDependency& link, const FmedaInput& in) {
    const auto& a = in.bom.at(link.refs.first);
    const auto& b = in.bom.at(link.refs.second);
    auto risk = [&](const char* cause) {
        if (!link.common_cause_risk.empty()) link.common_cause_risk += '|';
        link.common_cause_risk += cause;
    };
    const auto shared = [&](const auto& left, const auto& right, const char* cause) {
        if (!left || !right || (!left->empty() && !present(*left)) || (!right->empty() && !present(*right)))
            summary.reason = "incomplete_layout";
        else if (present(*left) && *left == *right) risk(cause);
    };
    shared(a.rail, b.rail, "shared_rail");
    shared(a.package, b.package, "shared_package");
    shared(a.connector, b.connector, "shared_connector");
    if (!a.x_mm || !a.y_mm || !b.x_mm || !b.y_mm) summary.reason = "incomplete_layout";
    else if (std::hypot(*a.x_mm - *b.x_mm, *a.y_mm - *b.y_mm) <= in.proximity_mm) risk("proximity");
    if (!link.common_cause_risk.empty() && link.beta_ccf.value_or(0) == 0)
        summary.reason = "beta_ccf_required";
}

// Constant rare-event rates. For either ordering, the first fault is
// latent for half the mission on average. Remove the shared intensity
// from both channels before multiplying their independent intensities.
void pair_rates(FmedaDependency& link, const FmedaRates& a, const FmedaRates& b, double lifetime_h) {
    const double x = a.multiple(), y = b.multiple();
    link.common_fit = link.beta_ccf.value_or(0) * std::min(x, y);
    const double ax = x - link.common_fit, by = y - link.common_fit;
    const double latent_a = x > 0 ? a.mpf_l * (ax / x) : 0;
    const double latent_b = y > 0 ? b.mpf_l * (by / y) : 0;
    link.dual_fit = (latent_a * by + latent_b * ax) * (lifetime_h * 0.5e-9);
    require(nonnegative(link.dual_fit), "Dual point FIT overflow");
}

void targets(FmedaMetrics& m, const FmedaGoal& goal) {
    const auto& r = m.rates;
    const double total = r.total();
    m.spfm = 1 - (r.spf + r.rf) / total;
    m.lfm = 1 - r.mpf_l / (r.safe + r.multiple());
    m.pmhf_fit = r.spf + r.rf + m.dual_fit + m.common_fit;
    require(nonnegative(m.pmhf_fit), "PMHF overflow");
    constexpr std::array min_spfm{0.90, 0.97, 0.99};
    constexpr std::array min_lfm{0.60, 0.80, 0.90};
    constexpr std::array max_pmhf{100., 100., 10.};
    const auto i = static_cast<unsigned>(goal.asil);
    m.asil_pass = m.spfm >= min_spfm[i] && m.lfm >= min_lfm[i] && m.pmhf_fit < max_pmhf[i];

    // IEC 61508 Route 1H, tables 2 and 3. Perception alone earns no
    // automatic diagnostic credit. Screen the high-demand upper limit
    // with dangerous undetected FIT, without claiming a system PFH.
    m.sff = (r.safe + r.mpf_d) / total;
    m.dangerous_undetected_fit = r.spf + r.rf + r.mpf_l + r.mpf_p;
    constexpr int type_a[4][3] = {{1,2,3}, {2,3,4}, {3,4,4}, {3,4,4}};
    constexpr int type_b[4][3] = {{0,1,2}, {1,2,3}, {2,3,4}, {3,4,4}};
    const int band = m.sff >= .99 ? 3 : m.sff >= .90 ? 2 : m.sff >= .60 ? 1 : 0;
    m.max_architectural_sil = goal.type_b ? type_b[band][goal.hft] : type_a[band][goal.hft];
    constexpr std::array upper_fit{10000., 1000., 100., 10.};
    m.sil_pass = m.max_architectural_sil >= goal.sil &&
                 m.dangerous_undetected_fit + m.common_fit < upper_fit[goal.sil - 1];
}

void summarize(const FmedaInput& in, const std::string& name, FmedaReport& out) {
    const auto& goal = in.goals.at(name);
    auto& summary = out.goals[name];
    std::map<std::string, FmedaRates> channels;
    FmedaMetrics m;
    for (const auto& row : out.worksheet) {
        if (row.goal != name) continue;
        if (!row.rates) {
            if (summary.reason.empty()) summary.reason = row.reason;
            continue;
        }
        accumulate(channels[row.ref], *row.rates);
        accumulate(m.rates, *row.rates);
    }
    std::set<std::string> paired;
    for (const auto& [refs, beta] : goal.beta_ccf) {
        const auto& [a, b] = refs;
        require(a < b && in.bom.contains(a) && in.bom.contains(b) &&
                paired.insert(a).second && paired.insert(b).second, "Invalid redundant pair");
        require(!beta || unit(*beta), "Invalid beta factor");
        auto& link = summary.dependencies.emplace_back();
        link.refs = refs;
        link.beta_ccf = beta;
        check_layout(summary, link, in);
    }
    if (!summary.reason.empty()) return;
    for (const auto& [ref, r] : channels) {
        if (r.mpf_l > 0 && !paired.contains(ref)) {
            summary.reason = "unpaired_latent_fault";
            return;
        }
    }
    for (auto& link : summary.dependencies) {
        const auto& a = channels.at(link.refs.first);
        const auto& b = channels.at(link.refs.second);
        if ((a.mpf_l > 0 && b.multiple() == 0) || (b.mpf_l > 0 && a.multiple() == 0)) {
            summary.reason = "missing_partner_rate";
            return;
        }
        pair_rates(link, a, b, in.lifetime_h);
        m.dual_fit += link.dual_fit;
        m.common_fit += link.common_fit;
    }
    if (m.rates.safe + m.rates.multiple() == 0) {
        summary.reason = "undefined_metric_denominator";
        return;
    }
    targets(m, goal);
    summary.metrics = m;
}

std::string number(double x) {
    char buffer[64];
    auto end = std::to_chars(buffer, buffer + sizeof(buffer), x).ptr;
    return {buffer, end};
}

std::string quote(std::string_view text, bool json) {
    std::string s = "\"";
    constexpr std::string_view hex = "0123456789abcdef";
    for (unsigned char c : text) {
        if (json && c < 32) {
            s += "\\u00";
            s += hex[c / 16];
            s += hex[c % 16];
        } else {
            if (c == '"' || (json && c == '\\')) s += json ? '\\' : '"';
            s += static_cast<char>(c);
        }
    }
    return s + '"';
}

// Generate both formats from the same typed fields. Null numeric cells
// remain empty in the CSV so that unknown FIT is distinct from zero.
struct Cell {
    std::string value;
    bool text = false;

    Cell() = default;
    Cell(const std::string& s) : value(s), text(true) {}
    Cell(const char* s) : value(s), text(true) {}
    Cell(double n) : value(number(n)) {}
    Cell(std::optional<double> n) : value(n ? number(*n) : "") {}
    Cell(bool b) : value(b ? "true" : "false") {}
};

using Record = std::map<std::string, Cell>;

void rates(Record& record, const FmedaRates& r) {
    record["lambda_SR"] = r.total();
    record["lambda_safe"] = r.safe;
    record["lambda_SPF"] = r.spf;
    record["lambda_RF"] = r.rf;
    record["lambda_MPF_L"] = r.mpf_l;
    record["lambda_MPF_D"] = r.mpf_d;
    record["lambda_MPF_P"] = r.mpf_p;
}

Record mode_record(const FmedaInput& in, const FmedaRow& row) {
    Record record{
        {"goal", row.goal}, {"ref", row.ref}, {"block", row.block},
        {"status", row.rates ? "ASSESSED" : "UNASSESSED"}, {"reason", row.reason},
        {"mode", row.mode ? modes[static_cast<unsigned>(*row.mode)] : "unknown"},
        {"fraction", row.fraction}, {"lambda_FIT", row.base_fit}, {"acceleration", row.acceleration},
        {"consequence", row.effect.consequence}, {"fault", faults[static_cast<unsigned>(row.effect.fault)]},
        {"injected_ohm", row.injected_ohm}, {"detection", row.detection}, {"detection_s", row.detection_s}
    };
    const auto& part = in.bom.at(row.ref);
    if (part.rail) record["rail"] = *part.rail;
    if (part.package) record["package"] = *part.package;
    if (part.connector) record["connector"] = *part.connector;
    record["x_mm"] = part.x_mm;
    record["y_mm"] = part.y_mm;
    if (in.models.contains(row.ref)) {
        const auto& model = in.models.at(row.ref);
        record["source"] = sources[static_cast<unsigned>(model.source)];
        record["citation"] = model.citation;
        if (model.temperature) {
            record["activation_eV"] = model.temperature->activation_ev;
            record["reference_C"] = model.temperature->reference_c;
            std::string bins;
            for (const auto& [c, fraction] : model.temperature->time_fraction_by_c) {
                if (!bins.empty()) bins += '|';
                bins += number(c) + "=" + number(fraction);
            }
            record["temperature_C_to_fraction"] = bins;
        }
    }
    if (row.effect.diagnostic) {
        const auto& d = *row.effect.diagnostic;
        record["mechanism"] = d.mechanism;
        record["signal"] = d.signal;
        record["DC_spf"] = d.dc_spf;
        record["DC_mpf"] = d.dc_mpf;
        record["interval_s"] = d.interval_s;
        if (d.window) {
            record["low_V"] = d.window->low_v;
            record["high_V"] = d.window->high_v;
        }
    }
    if (row.rates) rates(record, *row.rates);
    return record;
}

Record goal_record(const std::string& name, const FmedaGoal& goal, const FmedaSummary& summary) {
    Record record{
        {"goal", name}, {"ASIL", asils[static_cast<unsigned>(goal.asil)]},
        {"SIL", static_cast<double>(goal.sil)}, {"subsystem", goal.type_b ? "B" : "A"},
        {"HFT", static_cast<double>(goal.hft)}, {"reason", summary.reason},
        {"status", summary.metrics ? "ASSESSED" : "UNASSESSED"}
    };
    if (summary.metrics) {
        const auto& m = *summary.metrics;
        rates(record, m.rates);
        record["SPFM"] = m.spfm;
        record["LFM"] = m.lfm;
        record["PMHF_FIT"] = m.pmhf_fit;
        record["SFF"] = m.sff;
        record["dual_FIT"] = m.dual_fit;
        record["common_FIT"] = m.common_fit;
        record["dangerous_undetected_FIT"] = m.dangerous_undetected_fit;
        record["max_architectural_SIL"] = static_cast<double>(m.max_architectural_sil);
        record["ASIL_pass"] = m.asil_pass;
        record["SIL_pass"] = m.sil_pass;
    }
    return record;
}

void export_report(const FmedaInput& in, FmedaReport& out) {
    Record revision{
        {"certification_review", "screening_and_engineering_analysis_only"},
        {"variant", in.current.variant}, {"netlist_sha256", in.current.netlist_sha256},
        {"bom_sha256", in.current.bom_sha256}, {"evidence_variant", in.evidence.variant},
        {"evidence_netlist_sha256", in.evidence.netlist_sha256}, {"evidence_bom_sha256", in.evidence.bom_sha256},
        {"lifetime_h", in.lifetime_h}, {"proximity_mm", in.proximity_mm}
    };
    std::map<std::string, std::vector<Record>> groups;
    for (const auto& row : out.worksheet) groups["worksheet"].push_back(mode_record(in, row));
    auto& links = groups["dependencies"];
    for (const auto& [name, summary] : out.goals) {
        groups["goals"].push_back(goal_record(name, in.goals.at(name), summary));
        for (const auto& link : summary.dependencies) {
            Record record{
                {"goal", name}, {"ref", link.refs.first}, {"partner", link.refs.second},
                {"common_cause_risk", link.common_cause_risk}, {"beta_CCF", link.beta_ccf}
            };
            if (summary.metrics) {
                record["common_FIT"] = link.common_fit;
                record["dual_FIT"] = link.dual_fit;
            }
            links.push_back(std::move(record));
        }
    }

    std::set<std::string> columns;
    auto fields = [&](const Record& record) {
        bool first = true;
        for (const auto& [key, cell] : record) {
            columns.insert(key);
            if (!first) out.json += ',';
            first = false;
            out.json += quote(key, true) + ':';
            if (cell.text) out.json += quote(cell.value, true);
            else out.json += cell.value.empty() ? "null" : cell.value;
        }
    };
    out.json = "{";
    fields(revision);
    for (const auto& [group, records] : groups) {
        out.json += ',' + quote(group, true) + ":[";
        bool first = true;
        for (const auto& record : records) {
            if (!first) out.json += ',';
            first = false;
            out.json += '{';
            fields(record);
            out.json += '}';
        }
        out.json += ']';
    }
    out.json += "}\n";

    out.csv = "record";
    for (const auto& key : columns) out.csv += ',' + key;
    out.csv += '\n';
    for (const auto& [group, records] : groups) {
        for (const auto& record : records) {
            out.csv += group;
            for (const auto& key : columns) {
                out.csv += ',';
                const auto& values = revision.contains(key) ? revision : record;
                if (auto it = values.find(key); it != values.end()) {
                    const auto& cell = it->second;
                    out.csv += cell.text ? quote(cell.value, false) : cell.value;
                }
            }
            out.csv += '\n';
        }
    }
}

}  // namespace

FmedaReport FmedaSafetyAnalyzer::analyze(const FmedaInput& input) {
    validate(input);
    FmedaReport report;
    worksheet(input, report);
    for (const auto& [name, goal] : input.goals) summarize(input, name, report);
    export_report(input, report);
    return report;
}

}  // namespace kr
