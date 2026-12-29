// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/monte_carlo_yield.hpp"
#include "kr/external_spice_adapter.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using MC = MonteCarloYieldEngine;
using Sampling = MC::Sampling;
using Distribution = MC::Distribution;
using Column = std::vector<double>;
using Matrix = std::vector<Column>;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

struct SplitMix64 {
    std::uint64_t state;

    std::uint64_t next() {
        auto z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    double uniform() { return (static_cast<double>(next() >> 12) + .5) * 0x1p-52; }

    std::size_t index(std::size_t n) {
        std::uint64_t word;
        do word = next();
        while (word < (std::uint64_t{0} - n) % n);
        return static_cast<std::size_t>(word % n);
    }
};

// Avoid platform libm variation in the sample ledger. Reduce log to the
// atanh series on |t| <= 1/3 and exp to the Taylor series on |x| <= log(2)/2.
constexpr double ln2 = 0.69314718055994530942;
double natural_log(double x) {
    int exponent;
    const double m = std::frexp(x, &exponent) * 2;
    const double t = (m - 1) / (m + 1);
    double sum = 0;
    for (int k = 35; k > 0; k -= 2) sum = 1.0 / k + t * t * sum;
    return (exponent - 1) * ln2 + 2 * t * sum;
}

double exponential(double x) {
    if (x > 710) return std::numeric_limits<double>::infinity();
    if (x < -746) return 0;
    const int n = static_cast<int>(std::round(x / ln2));
    const double r = x - n * ln2;
    double sum = 1;
    for (int k = 16; k > 0; --k) sum = 1 + sum * r / k;
    return std::ldexp(sum, n);
}

double open_unit(double p) { return std::clamp(p, 0x1p-53, 1 - 0x1p-53); }

// Acklam's rational inverse normal approximation, with symmetric tails.
double normal(double p) {
    const double tail = std::min(p, 1 - p);
    if (tail < .02425) {
        const double q = std::sqrt(-2 * natural_log(tail));
        const double a = (((((-.007784894002430293 * q - .3223964580411365) * q - 2.400758277161838) * q -
                            2.549732539343734) *
                               q +
                           4.374664141464968) *
                              q +
                          2.938163982698783);
        const double b =
            ((((.007784695709041462 * q + .3224671290700398) * q + 2.445134137142996) * q + 3.754408661907416) *
                 q +
             1);
        return (p < .5 ? a : -a) / b;
    }
    const double q = p - .5, r = q * q;
    const double a =
        (((((-39.69683028665376 * r + 220.9460984245205) * r - 275.9285104469687) * r + 138.3577518672690) * r -
          30.66479806614716) *
             r +
         2.506628277459239);
    const double b =
        (((((-54.47609879822406 * r + 161.5858368580409) * r - 155.6989798598866) * r + 66.80131188771972) * r -
          13.28068155288572) *
             r +
         1);
    return q * a / b;
}

double cdf(double z) {
    if (std::abs(z) >= 8.3) return z < 0 ? 0 : 1;
    // Integrate the normal density by expanding (Phi(z)-1/2)/phi(z).
    double term = z, sum = z;
    for (int i = 3; i <= 241; i += 2) {
        term *= z * z / i;
        sum += term;
        if (std::abs(term) < 1e-18) break;
    }
    return std::clamp(.5 + sum * .398942280401432678 * exponential(-.5 * z * z), 0., 1.);
}

double marginal(const MC::Parameter& p, double u) {
    switch (p.distribution) {
    case Distribution::Gaussian: {
        const double k = p.truncate_sigma, left = cdf(-k);
        return std::clamp(normal(open_unit(left + u * (1 - 2 * left))), -k, k);
    }
    case Distribution::Uniform:
        return (2 * u - 1) * std::sqrt(3.);
    case Distribution::Triangular:
        return std::sqrt(6.) * (u < .5 ? std::sqrt(2 * u) - 1 : 1 - std::sqrt(2 * (1 - u)));
    case Distribution::LogNormal:
        return normal(u);
    case Distribution::DiscreteBin:
        for (const auto& bin : p.bins) {
            u -= bin.probability;
            if (u <= 0) return bin.offset;
        }
        return p.bins.back().offset;
    }
    throw std::invalid_argument("Unknown distribution");
}

struct Factor {
    std::vector<std::size_t> columns;
    Matrix lower;
};

struct Model {
    std::vector<std::size_t> device, lot;
    std::vector<Factor> factors;
    std::size_t dimensions{};
};

Model validate(const MC::Experiment& e) {
    require(e.runs && !e.parameters.empty() && !e.limits.empty(), "Expected runs, parameters and limits");
    Model model;
    std::map<std::string, std::size_t> refs, lots;
    std::set<std::string> names;
    for (const auto& limit : e.limits)
        require(!limit.name.empty() && names.insert(limit.name).second && std::isfinite(limit.lower) &&
                    std::isfinite(limit.upper) && limit.lower < limit.upper,
                "Invalid or duplicate yield limit");
    for (const auto& p : e.parameters) {
        require(!p.reference.empty() && refs.emplace(p.reference, model.device.size()).second,
                "Empty or duplicate parameter reference: " + p.reference);
        require(std::isfinite(p.nominal) && std::isfinite(p.dev_sigma) && p.dev_sigma >= 0 &&
                    std::isfinite(p.lot_sigma) && p.lot_sigma >= 0 && (!p.lot_sigma || !p.lot.empty()),
                "Invalid parameter scales or missing lot: " + p.reference);
        if (p.distribution == Distribution::Gaussian)
            require(std::isfinite(p.truncate_sigma) && p.truncate_sigma > 0,
                    "Expected positive Gaussian truncation");
        if (p.distribution == Distribution::LogNormal)
            require(p.nominal > 0, "Expected positive log-normal median");
        if (p.distribution == Distribution::DiscreteBin) {
            double sum = 0;
            for (const auto& b : p.bins) {
                require(std::isfinite(b.offset) && b.probability > 0, "Invalid discrete bin");
                sum += b.probability;
            }
            require(std::abs(sum - 1) <= 1e-12, "Bin probabilities must sum to one");
        }
        model.device.push_back(p.dev_sigma ? model.dimensions++ : 0);
        if (p.lot_sigma && lots.emplace(p.lot, model.dimensions).second) ++model.dimensions;
        model.lot.push_back(p.lot_sigma ? lots.at(p.lot) : 0);
    }
    std::set<std::string> grouped;
    for (const auto& group : e.groups) {
        const auto n = group.references.size();
        const auto& a = group.matrix;
        require(n >= 2 && a.size() == n, "Expected a square correlation matrix");
        Factor factor;
        for (std::size_t i = 0; i < n; ++i) {
            const auto& ref = group.references[i];
            require(refs.contains(ref) && e.parameters[refs.at(ref)].dev_sigma && grouped.insert(ref).second,
                    "Unknown, fixed or overlapping device correlation: " + ref);
            factor.columns.push_back(model.device[refs.at(ref)]);
            require(a[i].size() == n && a[i][i] == 1, "Expected square correlation matrix with unit diagonal");
            auto& row = factor.lower.emplace_back(i + 1);
            for (std::size_t j = 0; j <= i; ++j) {
                double v = a[i][j];
                require(v == a[j][i] && std::abs(v) <= 1, "Expected symmetric correlations in [-1,1]");
                for (std::size_t k = 0; k < j; ++k) v -= row[k] * factor.lower[j][k];
                if (i == j) {
                    require(v > 16 * std::numeric_limits<double>::epsilon() * n,
                            "Correlation matrix is not positive definite at " + ref);
                    row[j] = std::sqrt(v);
                } else
                    row[j] = v / factor.lower[j][j];
            }
        }
        model.factors.push_back(std::move(factor));
    }
    return model;
}

// Base-two Sobol direction numbers from primitive polynomials and initial odd
// numerators. Apply an independent digital shift per dimension from the seed.
struct Sobol {
    struct Polynomial {
        unsigned degree, coefficients;
        std::array<unsigned, 5> initial;
    };
    static constexpr Polynomial polynomials[] = {{1, 0, {1}},
                                                 {2, 1, {1, 3}},
                                                 {3, 1, {1, 3, 1}},
                                                 {3, 2, {1, 1, 1}},
                                                 {4, 1, {1, 1, 3, 3}},
                                                 {4, 4, {1, 3, 5, 13}},
                                                 {5, 2, {1, 1, 5, 5, 17}},
                                                 {5, 4, {1, 1, 5, 5, 5}},
                                                 {5, 7, {1, 1, 7, 11, 19}}};
    std::array<std::uint64_t, 64> direction{};
    std::uint64_t bits;

    Sobol(std::size_t dimension, SplitMix64& rng) : bits(rng.next()) {
        require(dimension <= std::size(polynomials), "Sobol supports up to ten independent dimensions");
        for (unsigned i = 0; i < 64; ++i) {
            if (!dimension) {
                direction[i] = std::uint64_t{1} << (63 - i);
                continue;
            }
            const auto& [s, a, m] = polynomials[dimension - 1];
            if (i < s)
                direction[i] = std::uint64_t{m[i]} << (63 - i);
            else {
                direction[i] = direction[i - s] ^ (direction[i - s] >> s);
                for (unsigned j = 1; j < s; ++j)
                    if ((a >> (s - 1 - j)) & 1U) direction[i] ^= direction[i - j];
            }
        }
    }

    double next(std::size_t row) {
        if (row) bits ^= direction[std::countr_zero(row)];
        return (static_cast<double>(bits >> 12) + .5) * 0x1p-52;
    }
};

Matrix uniforms(const MC::Experiment& e, std::size_t dimensions, Column& weights) {
    SplitMix64 rng{e.seed};
    Matrix u(dimensions, Column(e.runs));
    for (std::size_t j = 0; j < dimensions; ++j) {
        auto& column = u[j];
        if (e.sampling == Sampling::Sobol) {
            Sobol sequence(j, rng);
            for (std::size_t i = 0; i < e.runs; ++i) column[i] = sequence.next(i);
        } else if (e.sampling == Sampling::LatinHypercube) {
            for (std::size_t i = 0; i < e.runs; ++i) {
                column[i] = open_unit((i + rng.uniform()) / e.runs);
                std::swap(column[i], column[rng.index(i + 1)]);
            }
        } else if (e.sampling == Sampling::CornerStress) {
            // Pair each corner with its complement. Even a two-row screen
            // then exercises both tails of every dimension.
            for (std::size_t i = 0; i < e.runs; ++i) {
                const auto bit = j && j < std::numeric_limits<std::size_t>::digits ? (i >> j) : 0;
                column[i] = ((bit ^ i) & 1U) ? .999 : .001;
            }
        } else {
            for (double& x : column) x = rng.uniform();
        }
    }
    if (dimensions && e.sampling == Sampling::Importance) {
        // Equal mixture of nominal draws and one randomly selected dimension
        // restricted to its outer deciles. The mixture bounds weights by two.
        for (std::size_t i = 0; i < e.runs; ++i) {
            if (rng.uniform() < .5) {
                double& x = u[rng.index(dimensions)][i];
                x = open_unit(x * .2 + (x < .5 ? 0 : .8));
            }
            std::size_t tails = 0;
            for (const auto& col : u) tails += col[i] < .1 || col[i] >= .9;
            weights[i] = 1 / (.5 + 2.5 * tails / dimensions);
        }
    }
    return u;
}
}  // namespace

std::vector<MC::Draw> MC::sample(const Experiment& e) {
    const auto model = validate(e);
    Column weights(e.runs, 1);
    auto u = uniforms(e, model.dimensions, weights);
    std::vector<Draw> ledger;
    ledger.reserve(e.runs);
    for (std::size_t i = 0; i < e.runs; ++i) {
        for (const auto& [columns, lower] : model.factors) {
            Column scores;
            for (auto j : columns) scores.push_back(normal(u[j][i]));
            for (std::size_t j = 0; j < columns.size(); ++j)
                u[columns[j]][i] =
                    open_unit(cdf(std::inner_product(lower[j].begin(), lower[j].end(), scores.begin(), 0.)));
        }
        Draw draw{{}, weights[i]};
        for (std::size_t j = 0; j < e.parameters.size(); ++j) {
            const auto& p = e.parameters[j];
            double delta = 0;
            if (p.dev_sigma) delta += p.dev_sigma * marginal(p, u[model.device[j]][i]);
            if (p.lot_sigma) delta += p.lot_sigma * marginal(p, u[model.lot[j]][i]);
            require(std::isfinite(delta), "Sample offset overflow: " + p.reference);
            const bool log_normal = p.distribution == Distribution::LogNormal;
            const double value = log_normal ? p.nominal * exponential(delta) : p.nominal + delta;
            require(std::isfinite(value) && (!log_normal || value > 0), "Sample out of range: " + p.reference);
            draw.values.push_back(value);
        }
        ledger.push_back(std::move(draw));
    }
    return ledger;
}

namespace {
// Invert P(X >= k) for a binomial trial. Scale by the mode and walk both
// tails using ratios of adjacent masses, avoiding factorials and underflow
// of the starting probability for large samples.
double lower_bound_cp(std::size_t k, std::size_t n, double tail) {
    if (!k) return 0;
    double lo = 0, hi = 1;
    for (int iteration = 0; iteration < 56; ++iteration) {
        const double p = (lo + hi) / 2;
        if (p == 1) break;
        const auto mode = std::min(n, static_cast<std::size_t>((n + 1) * p));
        double mass = 1, total = 1, right = mode >= k ? 1 : 0;
        for (auto j = mode; j > 0 && mass > 1e-22; --j) {
            mass *= j * (1 - p) / ((n - j + 1) * p);
            total += mass;
            if (j > k) right += mass;
        }
        mass = 1;
        for (auto j = mode; j < n && mass > 1e-22; ++j) {
            mass *= (n - j) * p / ((j + 1) * (1 - p));
            total += mass;
            if (j + 1 >= k) right += mass;
        }
        if (right < tail * total)
            lo = p;
        else
            hi = p;
    }
    return (lo + hi) / 2;
}

Column ranks(const Column& values) {
    std::vector<std::size_t> order(values.size());
    std::iota(order.begin(), order.end(), std::size_t{});
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return values[a] < values[b]; });
    Column result(values.size());
    for (std::size_t i = 0; i < order.size();) {
        auto end = i + 1;
        while (end < order.size() && values[order[i]] == values[order[end]]) ++end;
        const double centered = (static_cast<double>(i) + end - order.size()) * .5;
        while (i < end) result[order[i++]] = centered;
    }
    return result;
}

double rho(const Column& a, const Column& b) {
    const auto dot = [](const Column& x, const Column& y) {
        return std::inner_product(x.begin(), x.end(), y.begin(), 0.);
    };
    const double scale = std::sqrt(dot(a, a) * dot(b, b));
    return scale ? dot(a, b) / scale : 0;  // Constant inputs have no ranking signal.
}

bool inside(const MC::Limit& limit, double value) { return value >= limit.lower && value <= limit.upper; }

MC::Metric summarize(const MC::Experiment& e, const MC::Result& result, std::size_t index) {
    MC::Metric m{};
    m.limit = e.limits[index];
    Column values, failures;
    double mean = 0, squares = 0, moving_range = 0;
    for (const auto& row : result.evaluations) {
        if (row.status != MC::Status::Converged) continue;
        const double x = row.metrics[index];
        if (!values.empty()) moving_range += std::abs(x - values.back());
        values.push_back(x);
        failures.push_back(!inside(m.limit, x));
        if (failures.back()) ++m.failed;
        const double delta = x - mean;
        mean += delta / values.size();
        squares += delta * (x - mean);
    }
    if (values.empty()) return m;
    m.passed = values.size() - m.failed;
    const auto [lo, hi] = std::minmax_element(values.begin(), values.end());
    const std::size_t bins = *lo == *hi ? 1 : 10;
    for (std::size_t i = 0; i < bins; ++i)
        m.histogram.push_back(
            {std::lerp(*lo, *hi, double(i) / bins), std::lerp(*lo, *hi, double(i + 1) / bins)});
    for (std::size_t i = 0; i < values.size(); ++i) {
        auto& bin = *std::find_if(m.histogram.begin(), m.histogram.end(),
                                  [&](const auto& b) { return values[i] <= b.upper; });
        if (failures[i])
            ++bin.failed;
        else
            ++bin.passed;
    }
    // Individuals/moving-range chart, d2(2) = 2/sqrt(pi). Only an iid
    // sequence has a meaningful moving range in generation order.
    if (values.size() > 1 && e.sampling != Sampling::CornerStress && e.sampling != Sampling::Importance) {
        const double margin = std::min(mean - m.limit.lower, m.limit.upper - mean) / 3;
        const double overall = std::sqrt(squares / (values.size() - 1));
        const double within = moving_range / (values.size() - 1) / 1.1283791670955126;
        if (overall > 0 && std::isfinite(margin / overall)) m.ppk = margin / overall;
        if (e.sampling == Sampling::Independent && within > 0 && std::isfinite(margin / within))
            m.cpk = margin / within;
    }
    const auto output = ranks(values), loss = ranks(failures);
    for (std::size_t j = 0; j < e.parameters.size(); ++j) {
        Column inputs, deviations;
        for (std::size_t i = 0; i < result.ledger.size(); ++i) {
            if (result.evaluations[i].status != MC::Status::Converged) continue;
            const double x = result.ledger[i].values[j];
            inputs.push_back(x);
            deviations.push_back(std::abs(x - e.parameters[j].nominal));
        }
        const auto input = ranks(inputs);
        m.tornado.push_back(
            {e.parameters[j].reference, rho(input, output), rho(input, loss), rho(ranks(deviations), loss)});
    }
    const auto score = [](const MC::Sensitivity& s) {
        return std::max(std::abs(s.failure_rho), std::abs(s.deviation_rho));
    };
    std::stable_sort(m.tornado.begin(), m.tornado.end(), [&](const auto& a, const auto& b) {
        if (score(a) != score(b)) return score(a) > score(b);
        return std::abs(a.spearman) > std::abs(b.spearman);
    });
    return m;
}

std::string escape(const std::string& name, bool html) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    for (unsigned char c : name) {
        if (html && c == '<')
            out << "&lt;";
        else if (html && c == '>')
            out << "&gt;";
        else if (html && c == '&')
            out << "&amp;";
        else if (!html && c < 32)
            out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c);
        else {
            if (!html && (c == '"' || c == '\\')) out << '\\';
            out << c;
        }
    }
    return out.str();
}

std::string number(std::optional<double> value) {
    if (!value) return "null";
    char buffer[64];
    const auto end = std::to_chars(buffer, buffer + sizeof(buffer), *value, std::chars_format::general);
    return {buffer, end.ptr};
}

void report(const MC::Experiment& e, MC::Result& r) {
    std::ostringstream json, html;
    json.imbue(std::locale::classic());
    html.imbue(std::locale::classic());
    constexpr std::array modes{"Independent", "LatinHypercube", "Sobol", "Importance", "CornerStress"};
    const auto mode = modes.at(static_cast<std::size_t>(e.sampling));
    json << std::setprecision(17) << R"({"seed":")" << e.seed << R"(","sampling":")" << mode << R"(","runs":)"
         << e.runs << R"(,"converged_runs":)" << r.converged_runs << R"(,"censored_runs":)" << r.censored_runs
         << R"(,"timed_out_runs":)" << r.timed_out_runs << R"(,"passed_runs":)" << r.passed_runs
         << R"(,"point_yield":)" << number(r.point_yield) << R"(,"conservative_yield":)" << r.conservative_yield
         << R"(,"yield_ci_low":)" << number(r.yield_ci_low) << R"(,"yield_ci_high":)" << number(r.yield_ci_high)
         << R"(,"yield_ci99_low":)" << number(r.yield_ci99_low) << R"(,"yield_ci99_high":)"
         << number(r.yield_ci99_high) << R"(,"metrics":[)";
    html << "<!doctype html><meta charset=utf-8><title>Circuit yield</title><h1>" << mode
         << (e.sampling == Sampling::CornerStress ? " stress fractions only" : " yield") << "</h1><p>Seed "
         << e.seed << ". Passed " << r.passed_runs << " of " << e.runs << ". Converged " << r.converged_runs
         << ". Censored " << r.censored_runs << " (timeouts " << r.timed_out_runs
         << ").</p><p>Among converged draws " << number(r.point_yield)
         << ". Counting censored draws as failures " << r.conservative_yield << ".</p>";
    if (r.yield_ci_low)
        html << "<p>Exact 95% interval [" << *r.yield_ci_low << ", " << *r.yield_ci_high
             << "]. Exact 99% interval [" << *r.yield_ci99_low << ", " << *r.yield_ci99_high << "].</p>";
    else
        html << "<p>Dependent or weighted draws. No binomial interval.</p>";
    html << "<p>Histograms and rank correlations use unweighted converged draws. Null means unavailable.</p>";
    for (const auto& m : r.metrics) {
        if (&m != &r.metrics.front()) json << ',';
        json << R"({"name":")" << escape(m.limit.name, false) << R"(","lower":)" << m.limit.lower
             << R"(,"upper":)" << m.limit.upper << R"(,"passed":)" << m.passed << R"(,"failed":)" << m.failed
             << R"(,"cpk":)" << number(m.cpk) << R"(,"ppk":)" << number(m.ppk) << R"(,"histogram":[)";
        html << "<h2>" << escape(m.limit.name, true) << " [" << m.limit.lower << ", " << m.limit.upper
             << "]</h2><p>Passed " << m.passed << ". Failed " << m.failed << ". Cpk " << number(m.cpk)
             << ". Ppk " << number(m.ppk) << ".</p><table><tr><th>Range<th>Pass<th>Fail";
        for (const auto& b : m.histogram) {
            if (&b != &m.histogram.front()) json << ',';
            json << R"({"lower":)" << b.lower << R"(,"upper":)" << b.upper << R"(,"passed":)" << b.passed
                 << R"(,"failed":)" << b.failed << '}';
            html << "<tr><td>" << b.lower << " to " << b.upper << "<td>" << b.passed << "<td>" << b.failed;
        }
        json << R"(],"tornado":[)";
        html << "</table><table><tr><th>Input<th>Output rho<th>Failure rho<th>Deviation vs failure";
        for (const auto& s : m.tornado) {
            if (&s != &m.tornado.front()) json << ',';
            json << R"({"reference":")" << escape(s.reference, false) << R"(","spearman":)" << s.spearman
                 << R"(,"failure_rho":)" << s.failure_rho << R"(,"deviation_rho":)" << s.deviation_rho << '}';
            html << "<tr><td>" << escape(s.reference, true) << "<td>" << s.spearman << "<td>" << s.failure_rho
                 << "<td>" << s.deviation_rho;
        }
        html << "</table>";
        json << "]}";
    }
    json << "]}";
    r.json = json.str();
    r.html = html.str();
}
}  // namespace

MC::Result MC::replay(const Experiment& e, std::vector<Draw> ledger, const Evaluator& evaluate) {
    validate(e);
    require(ledger.size() == e.runs && evaluate, "Expected complete ledger and evaluator");
    Result result;
    result.ledger = std::move(ledger);
    double total = 0, converged = 0, passed = 0;
    const auto finite = [](double x) { return std::isfinite(x); };
    for (const auto& draw : result.ledger) {
        require(draw.values.size() == e.parameters.size() &&
                    std::all_of(draw.values.begin(), draw.values.end(), finite) && draw.weight > 0 &&
                    finite(draw.weight) && (e.sampling == Sampling::Importance || draw.weight == 1),
                "Invalid ledger row or weight");
        total += draw.weight;
        auto& row = result.evaluations.emplace_back();
        try {
            row = evaluate(draw.values);
        } catch (const std::exception& error) {
            row = {{}, Status::NonConvergent, error.what()};
        }
        if (row.status == Status::Converged && (row.metrics.size() != e.limits.size() ||
                                                !std::all_of(row.metrics.begin(), row.metrics.end(), finite)))
            row = {{}, Status::InvalidOutput, "Missing or non-finite yield metric"};
        if (row.status != Status::Converged) {
            ++result.censored_runs;
            result.timed_out_runs += row.status == Status::TimedOut;
            continue;
        }
        ++result.converged_runs;
        converged += draw.weight;
        if (std::equal(e.limits.begin(), e.limits.end(), row.metrics.begin(), inside)) {
            ++result.passed_runs;
            passed += draw.weight;
        }
    }
    require(finite(total), "Ledger weight overflow");
    if (converged) result.point_yield = passed / converged;
    result.conservative_yield = passed / total;
    if (e.sampling == Sampling::Independent) {
        result.yield_ci_low = lower_bound_cp(result.passed_runs, e.runs, .025);
        result.yield_ci_high = 1 - lower_bound_cp(e.runs - result.passed_runs, e.runs, .025);
        result.yield_ci99_low = lower_bound_cp(result.passed_runs, e.runs, .005);
        result.yield_ci99_high = 1 - lower_bound_cp(e.runs - result.passed_runs, e.runs, .005);
    }
    for (std::size_t i = 0; i < e.limits.size(); ++i) result.metrics.push_back(summarize(e, result, i));
    report(e, result);
    return result;
}

MC::Result MC::run(const Experiment& e, const Evaluator& evaluate) { return replay(e, sample(e), evaluate); }

MC::Evaluator MC::spice(const Experiment& e, std::string deck, std::vector<Probe> probes, bool external) {
    validate(e);
    require(probes.size() == e.limits.size(), "Expected one SPICE probe per metric");
    // The external raw waveform has no assertion verdict. Use the same
    // explicit yield limits on both paths instead of dropping a deck limit.
    std::istringstream cards(deck);
    for (std::string line; std::getline(cards, line);) {
        const auto pos = line.find_first_not_of(" \t\r\v\f(),");
        if (pos == std::string::npos) continue;
        std::string card = line.substr(pos, 7);
        for (auto& c : card)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        require(card != ".assert", "Specify yield limits in the experiment instead of .assert");
    }
    std::vector<std::string> tokens;
    for (const auto& p : e.parameters) {
        tokens.push_back("{" + p.reference + "}");
        require(deck.find(tokens.back()) != std::string::npos, "Missing SPICE parameter " + p.reference);
    }
    return [deck = std::move(deck), tokens = std::move(tokens), probes = std::move(probes),
            external](std::span<const double> values) {
        require(values.size() == tokens.size(), "Wrong SPICE parameter count");
        auto input = deck;
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const auto literal = number(values[i]);
            for (auto pos = input.find(tokens[i]); pos != std::string::npos;
                 pos = input.find(tokens[i], pos + literal.size()))
                input.replace(pos, tokens[i].size(), literal);
        }
        SpiceOptions options;
        options.engine = external ? "ngspice" : "native";
        options.max_points = 1000000;
        const auto wave =
            external ? detail::isolated_reference(input, options).wave : simulate_spice(input, options);
        if (!wave.passed || !wave.diagnostic.empty())
            return Evaluation{{}, Status::NonConvergent, wave.diagnostic};
        Evaluation result;
        for (const auto& probe : probes) {
            const auto it = std::find_if(wave.probes.begin(), wave.probes.end(),
                                         [&](const auto& trace) { return trace.node == probe.node; });
            if (it == wave.probes.end())
                return Evaluation{{}, Status::InvalidOutput, "Missing probe " + probe.node};
            if (probe.reading == Reading::Bandwidth) {
                const auto bandwidth = SpiceWaveform(wave.axis, it->samples).bandwidth();
                if (!bandwidth) return Evaluation{{}, Status::InvalidOutput, "No bandwidth crossing"};
                result.metrics.push_back(*bandwidth);
            } else {
                const auto value = it->samples.at(probe.sample_index);
                result.metrics.push_back(probe.reading == Reading::Real ? value.real() : std::abs(value));
            }
        }
        return result;
    };
}
}  // namespace kr
