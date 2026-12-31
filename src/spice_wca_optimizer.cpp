// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_wca_opt.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <sstream>
#include <set>
#include <stdexcept>

namespace kr::wca {
namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}
double finite(double x) {
    require(std::isfinite(x), "non-finite measurement or arithmetic overflow");
    return x;
}
std::vector<double> measure(const Evaluator& run, const std::vector<double>& x, std::size_t count) {
    auto result = run(x);
    if (result.status != MonteCarloYieldEngine::Status::Converged)
        throw std::runtime_error("simulation failed: " + result.diagnostic);
    require(!result.metrics.empty() && (!count || count == result.metrics.size()),
            "inconsistent measurement count");
    for (double v : result.metrics)
        finite(v);
    return result.metrics;
}

void unique(std::set<std::string>& ids, const std::string& name) {
    require(!name.empty() && ids.insert(name).second, "missing or duplicate name");
}

std::vector<double> values(const Variable& var) {
    constexpr int e24[] = {10, 11, 12, 13, 15, 16, 18, 20, 22, 24, 27, 30,
                           33, 36, 39, 43, 47, 51, 56, 62, 68, 75, 82, 91};
    constexpr int e96[] = {100, 102, 105, 107, 110, 113, 115, 118, 121, 124, 127, 130, 133, 137, 140, 143,
                           147, 150, 154, 158, 162, 165, 169, 174, 178, 182, 187, 191, 196, 200, 205, 210,
                           215, 221, 226, 232, 237, 243, 249, 255, 261, 267, 274, 280, 287, 294, 301, 309,
                           316, 324, 332, 340, 348, 357, 365, 374, 383, 392, 402, 412, 422, 432, 442, 453,
                           464, 475, 487, 499, 511, 523, 536, 549, 562, 576, 590, 604, 619, 634, 649, 665,
                           681, 698, 715, 732, 750, 768, 787, 806, 825, 845, 866, 887, 909, 931, 953, 976};
    require(var.series >= Series::E12 && var.series <= Series::E96 && var.lower >= 1e-18 &&
                var.lower <= var.initial && var.initial <= var.upper && var.upper <= 1e15,
            "invalid component bounds or series");
    const bool fine = var.series == Series::E96;
    auto codes = fine ? std::span<const int>(e96) : std::span<const int>(e24);
    std::vector<double> grid;
    for (int decade = -18; decade <= 15; ++decade) {
        const auto suffix = "e" + std::to_string(decade - (fine ? 2 : 1));
        for (std::size_t i = 0; i < codes.size(); i += var.series == Series::E12 ? 2 : 1) {
            const auto digits = std::to_string(codes[i]) + suffix;
            double v{};
            auto parsed = kr::from_chars_double(digits.data(), digits.data() + digits.size(), v);
            require(parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size(),
                    "invalid preferred value");
            if (v >= var.lower && v <= var.upper) grid.push_back(v);
        }
    }
    require(!grid.empty(), "no preferred value in range");
    return grid;
}

std::string decimal(double value) {
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), finite(value));
    return {buffer, result.ptr};
}
// A candidate can define devices, but cannot append a top-level stimulus
// or a second analysis to the common experiment. This is not a simulator sandbox.
void check_model(const std::string& deck) {
    require(deck.find('\0') == deck.npos && deck.find('\r') == deck.npos, "expected LF model text");
    std::istringstream input(deck);
    bool subcircuit = false, definition = false;
    for (std::string line; std::getline(input, line);) {
        const auto start = line.find_first_not_of(" \t");
        if (start == line.npos || line[start] == '*') continue;
        auto token = line.substr(start, line.find_first_of(" \t", start) - start);
        for (char& ch : token)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        if (token == ".subckt") {
            require(!subcircuit, "nested subcircuit");
            subcircuit = true;
            definition = true;
        } else if (token == ".ends") {
            require(subcircuit, "unexpected subcircuit end");
            subcircuit = false;
        } else if (token == ".model") {
            definition = true;
        } else {
            require((definition && token.front() == '+') ||
                        (subcircuit && (token.front() != '.' || token == ".param")),
                    "unexpected top-level component or analysis in model");
        }
    }
    require(definition && !subcircuit, "missing or incomplete model");
    lint_spice_model(deck);
}
void table_id(const std::string& name) {
    require(!name.empty() &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
                    std::string::npos,
            "invalid table identifier");
}

Trial score(const std::vector<double>& input, std::span<const Target> targets, const Evaluator& run) {
    Trial t;
    t.inputs = input;
    t.metrics = measure(run, input, targets.size());
    for (std::size_t j = 0; j < targets.size(); ++j) {
        const auto& goal = targets[j];
        const double m = t.metrics[j], error = m - goal.desired;
        t.errors.push_back(error);
        if (m < goal.lower || m > goal.upper)
            t.violations.push_back({goal.metric, m, goal.lower, goal.upper});
        const double r = error / goal.scale;
        t.score = finite(t.score + r * r);
    }
    t.in_spec = t.violations.empty();
    return t;
}
} // namespace

std::vector<Corners> analyze(std::span<const Parameter> parameters, const Evaluator& run, double step,
                             double sigma_factor) {
    require(!parameters.empty() && parameters.size() <= 16 && step > 0 && step < 1,
            "invalid corner count or difference step");
    require(finite(sigma_factor) > 0, "invalid sigma factor");
    std::vector<double> x, half;
    std::set<std::string> ids;
    for (const auto& p : parameters) {
        unique(ids, p.reference);
        require(finite(p.nominal) != 0 && p.tolerance >= 0 && p.tolerance < 1,
                "invalid nominal or tolerance");
        x.push_back(p.nominal);
        const double delta = std::abs(p.nominal) * p.tolerance;
        require(p.tolerance == 0 ||
                    (finite(p.nominal - delta) < p.nominal && finite(p.nominal + delta) > p.nominal),
                "unrepresentable tolerance");
        half.push_back(delta);
    }
    const auto nominal = measure(run, x, 0);
    std::vector<Corners> result(nominal.size());
    // A zero derivative gives no direction. Accept it only for a flat response.
    auto agrees = [](double d, double low, double high) {
        return d > 0 ? low <= high : d < 0 ? low >= high : low == high;
    };
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        const double center = x[i], h = std::abs(center) * step;
        const double lo = finite(center - h), hi = finite(center + h);
        require(lo < center && center < hi, "unrepresentable difference step");
        x[i] = lo;
        const auto a = measure(run, x, result.size());
        x[i] = hi;
        const auto b = measure(run, x, result.size());
        x[i] = center;
        for (std::size_t j = 0; j < result.size(); ++j) {
            const double d = finite((b[j] - a[j]) / finite(hi - lo));
            const int sign = half[i] == 0 ? 0 : d < 0 ? -1 : 1;
            Sensitivity s{parameters[i].reference, d, {}, -sign, sign};
            if (nominal[j] != 0) s.normalized = finite(d * center / nominal[j]);
            const double shift = d * half[i];
            s.variance = finite(shift * shift);
            s.sign_agrees = agrees(d, a[j], nominal[j]) && agrees(d, nominal[j], b[j]);
            result[j].partials.push_back(s);
        }
    }

    // Check every edge. An interaction can reverse one slope even when the
    // two selected corners still bracket the nominal measurement.
    const auto count = std::size_t{1} << x.size();
    require(result.size() <= 8000000 / count, "too many vertex measurements");
    std::vector<std::vector<double>> vertices;
    vertices.reserve(count);
    for (std::size_t mask = 0; mask < count; ++mask) {
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = parameters[i].nominal + ((mask >> i) & 1 ? half[i] : -half[i]);
        const auto& y = vertices.emplace_back(measure(run, x, result.size()));
        for (std::size_t i = 0; i < x.size(); ++i) {
            const auto bit = std::size_t{1} << i;
            if (!(mask & bit)) continue;
            for (std::size_t j = 0; j < result.size(); ++j) {
                auto& s = result[j].partials[i];
                s.sign_agrees &= agrees(s.derivative, vertices[mask ^ bit][j], y[j]);
            }
        }
    }
    for (std::size_t j = 0; j < result.size(); ++j) {
        auto& m = result[j];
        m.nominal = nominal[j];
        double variance = 0;
        std::size_t maximum = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const auto& s = m.partials[i];
            variance += s.variance;
            if (s.maximum_sign > 0) maximum |= std::size_t{1} << i;
            m.minimum_inputs.push_back(parameters[i].nominal + s.minimum_sign * half[i]);
            m.maximum_inputs.push_back(parameters[i].nominal + s.maximum_sign * half[i]);
        }
        const double radius = sigma_factor * std::sqrt(variance);
        m.rss_min = finite(m.nominal - radius);
        m.rss_max = finite(m.nominal + radius);
        m.ev_min = vertices[(count - 1) ^ maximum][j];
        m.ev_max = vertices[maximum][j];
        m.monotonic = m.ev_min <= m.nominal && m.nominal <= m.ev_max;
        // Probe just inside each selected vertex. An endpoint can turn
        // back even when the slope across the full edge has the right sign.
        for (bool upper : {false, true}) {
            x = upper ? m.maximum_inputs : m.minimum_inputs;
            const double corner = upper ? m.ev_max : m.ev_min;
            for (std::size_t i = 0; i < x.size(); ++i) {
                auto& s = m.partials[i];
                if (half[i] > 0) {
                    const double end = x[i];
                    const double h = std::min(half[i], std::abs(parameters[i].nominal) * step);
                    x[i] += end < parameters[i].nominal ? h : -h;
                    require(x[i] != end, "unrepresentable corner step");
                    const double inside = measure(run, x, result.size())[j];
                    s.sign_agrees &= end < x[i] ? agrees(s.derivative, corner, inside)
                                                 : agrees(s.derivative, inside, corner);
                    x[i] = end;
                }
                m.monotonic &= s.sign_agrees;
            }
        }
    }
    return result;
}

ModelComparison compare_models(std::string_view experiment, const std::map<std::string, std::string>& models,
                               const std::string& baseline,
                               const std::function<Metrics(std::string_view)>& evaluate) {
    return compare_models(experiment, models, baseline,
                          [&](const std::string&, std::string_view text) { return evaluate(text); });
}

ModelComparison compare_models(std::string_view experiment, const std::map<std::string, std::string>& models,
                               const std::string& baseline,
                               const std::function<Metrics(const std::string&, std::string_view)>& evaluate) {
    constexpr std::string_view slot = "{model}";
    auto pos = experiment.find(slot);
    require(pos != experiment.npos && (!pos || experiment[pos - 1] == '\n') &&
                (pos + slot.size() == experiment.size() || experiment[pos + slot.size()] == '\n') &&
                experiment.find(slot, pos + slot.size()) == experiment.npos && models.contains(baseline),
            "expected one model slot and a baseline");
    ModelComparison out;
    for (const auto& [id, deck] : models) {
        table_id(id);
        check_model(deck);
        auto text = std::string(experiment).replace(pos, slot.size(), deck);
        out.rows.emplace(id, evaluate(id, text));
    }
    const auto& base = out.rows.at(baseline);
    require(!base.empty(), "no model readings");
    out.csv = "model,metric,value,delta\n";
    for (const auto& [name, row] : out.rows) {
        require(row.size() == base.size(), "different model metric count");
        for (const auto& [key, v] : row) {
            table_id(key);
            require(base.contains(key), "inconsistent model metric");
            const double delta = finite(v - base.at(key));
            out.deltas[name][key] = delta;
            out.csv += name + "," + key + "," + decimal(v) + "," + decimal(delta) + "\n";
        }
    }
    return out;
}

Optimization optimize(std::span<const Variable> variables, std::span<const Target> targets,
                      const Evaluator& run, int rounds) {
    require(!variables.empty() && !targets.empty() && rounds > 0 && rounds <= 256, "invalid search size");
    std::set<std::string> names;
    std::vector<double> x, steps;
    std::vector<std::vector<double>> grids;
    for (const auto& v : variables) {
        unique(names, v.reference);
        grids.push_back(values(v));
        x.push_back(v.initial);
        steps.push_back((v.upper - v.lower) / 4);
    }
    names.clear();
    for (const auto& t : targets) {
        unique(names, t.metric);
        require(finite(t.lower) <= t.desired && t.desired <= finite(t.upper) && finite(t.scale) > 0,
                "invalid target");
    }
    auto trial = [&](const std::vector<double>& input) { return score(input, targets, run); };
    auto better = [](const Trial& a, const Trial& b) {
        return a.in_spec != b.in_spec ? a.in_spec : a.score < b.score;
    };
    auto refine = [&](Trial& best, bool discrete) {
        for (int round = 0; round < rounds; ++round) {
            bool changed = false;
            for (std::size_t i = 0; i < x.size(); ++i) {
                const auto& v = variables[i];
                auto point = best.inputs;
                const double center = point[i];
                const auto& grid = grids[i];
                const auto at = std::lower_bound(grid.begin(), grid.end(), center);
                for (int direction : {-1, 1}) {
                    if (discrete) {
                        if ((direction < 0 && at == grid.begin()) || (direction > 0 && at + 1 == grid.end()))
                            continue;
                        point[i] = at[direction];
                    } else
                        point[i] = std::clamp(center + direction * steps[i], v.lower, v.upper);
                    if (point[i] == center) continue;
                    auto candidate = trial(point);
                    if (better(candidate, best)) {
                        best = std::move(candidate);
                        changed = true;
                    }
                }
            }
            if (!changed && discrete) break;
            if (!changed)
                for (double& step : steps)
                    step /= 2;
        }
    };
    auto continuous = trial(x);
    refine(continuous, false);
    std::vector<std::span<const double>> neighbours;
    std::size_t combinations = 1;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double center = continuous.inputs[i];
        const auto nearest = std::min_element(grids[i].begin(), grids[i].end(), [&](double a, double b) {
            return std::abs(a - center) < std::abs(b - center);
        });
        x[i] = *nearest;
        const auto first = nearest == grids[i].begin() ? nearest : nearest - 1;
        const auto last = nearest + 1 == grids[i].end() ? nearest + 1 : nearest + 2;
        combinations *= neighbours.emplace_back(first, last).size();
        require(combinations <= 59049, "too many preferred value combinations");
    }
    auto snapped = trial(x);
    const auto rounded = x;
    for (std::size_t code = 0; code < combinations; ++code) {
        auto n = code;
        for (std::size_t i = 0; i < x.size(); ++i) {
            x[i] = neighbours[i][n % neighbours[i].size()];
            n /= neighbours[i].size();
        }
        if (x == rounded) continue;
        auto candidate = trial(x);
        if (better(candidate, snapped)) snapped = std::move(candidate);
    }
    refine(snapped, true);
    return {std::move(continuous), std::move(snapped)};
}

VerifiedOptimization optimize_spice(std::span<const Variable> vars, std::span<const Target> targets,
                                    const std::string& deck, const std::vector<MonteCarloYieldEngine::Probe>& probes,
                                    int rounds) {
    using MC = MonteCarloYieldEngine;
    MC::Experiment experiment{};
    experiment.runs = 1;
    for (const auto& v : vars) experiment.parameters.push_back({v.reference, v.initial});
    // The probe adapter needs a unique name and a nonempty interval.
    // Only score() applies the actual bounds, including equality targets.
    for (const auto& t : targets) experiment.limits.push_back({t.metric, 0, 1});
    auto fit = optimize(vars, targets, MC::spice(experiment, deck, probes), rounds);
    const auto reference = MC::spice(experiment, deck, probes, true);
    Optimization replay{score(fit.continuous.inputs, targets, reference),
                        score(fit.snapped.inputs, targets, reference)};
    return {std::move(fit), std::move(replay)};
}
} // namespace kr::wca
