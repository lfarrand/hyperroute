// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_wca_optimizer.hpp"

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
}
void table_id(const std::string& name) {
    require(!name.empty() &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
                    std::string::npos,
            "invalid table identifier");
}
} // namespace

std::vector<Corners> analyze(std::span<const Parameter> parameters, const Evaluator& run, double step) {
    require(!parameters.empty() && parameters.size() <= 16 && step > 0 && step < 1,
            "invalid corner count or difference step");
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
    std::vector<double> rss(nominal.size());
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
            const double d = finite((b[j] - a[j]) / (hi - lo));
            Sensitivity s{parameters[i].reference, d, {}, 0, 0};
            if (nominal[j] != 0) s.normalized = finite(d * center / nominal[j]);
            result[j].partials.push_back(s);
            rss[j] = std::hypot(rss[j], d * half[i]);
        }
    }
    for (std::size_t mask = 0; mask < (std::size_t{1} << parameters.size()); ++mask) {
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = finite(parameters[i].nominal + ((mask >> i) & 1 ? half[i] : -half[i]));
        auto y = measure(run, x, result.size());
        for (std::size_t j = 0; j < result.size(); ++j) {
            auto& m = result[j];
            if (!mask || y[j] < m.ev_min) {
                m.ev_min = y[j];
                m.minimum_inputs = x;
            }
            if (!mask || y[j] > m.ev_max) {
                m.ev_max = y[j];
                m.maximum_inputs = x;
            }
        }
    }
    for (std::size_t j = 0; j < result.size(); ++j) {
        auto& m = result[j];
        m.nominal = nominal[j];
        m.rss_min = finite(m.nominal - rss[j]);
        m.rss_max = finite(m.nominal + rss[j]);
        for (std::size_t i = 0; i < x.size(); ++i) {
            auto sign = [&](double v) { return (v > parameters[i].nominal) - (v < parameters[i].nominal); };
            m.partials[i].minimum_sign = sign(m.minimum_inputs[i]);
            m.partials[i].maximum_sign = sign(m.maximum_inputs[i]);
        }
    }
    return result;
}

ModelComparison compare_models(std::string_view experiment, const std::map<std::string, std::string>& models,
                               const std::string& baseline,
                               const std::function<Metrics(std::string_view)>& evaluate) {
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
        out.rows.emplace(id, evaluate(text));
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
    auto trial = [&](const std::vector<double>& input) {
        Trial t;
        t.inputs = input;
        t.metrics = measure(run, input, targets.size());
        for (std::size_t j = 0; j < targets.size(); ++j) {
            const auto& goal = targets[j];
            const double m = t.metrics[j], error = m - goal.desired;
            t.errors.push_back(error);
            t.in_spec &= m >= goal.lower && m <= goal.upper;
            const double r = error / goal.scale;
            t.score = finite(t.score + r * r);
        }
        return t;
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
                    if (candidate.in_spec != best.in_spec ? candidate.in_spec
                                                          : candidate.score < best.score) {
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
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double center = continuous.inputs[i];
        x[i] = *std::min_element(grids[i].begin(), grids[i].end(), [&](double a, double b) {
            return std::abs(a - center) < std::abs(b - center);
        });
    }
    auto snapped = trial(x);
    refine(snapped, true);
    return {std::move(continuous), std::move(snapped)};
}
} // namespace kr::wca
