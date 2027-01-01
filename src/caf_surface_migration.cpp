// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/caf_surface_migration.hpp"
#include "kr/multiphysics_materials.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr::migration {
namespace {
void check(bool ok, const char* reason) {
    if (!ok)
        throw std::invalid_argument(reason);
}
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool named(const std::string& id) {
    return id.find_first_not_of(" \t\r\n") != std::string::npos;
}
void consider(Trace& best, Leg a, std::optional<Leg> b = {}) {
    const double length = a.length_mm + (b ? b->length_mm : 0);
    if (positive(a.length_mm) && (!b || positive(b->length_mm)) && positive(length) &&
        (best.legs.empty() || length < best.length_mm)) {
        best = {{a}, length};
        if (b)
            best.legs.push_back(*b);
    }
}

// For a fibre at y, the wall is this far from the centre along the fibre.
double chord(double radius, double offset) {
    return std::sqrt((radius - std::abs(offset)) * (radius + std::abs(offset)));
}
void direct(Trace& best, Direction direction, Band band, Hole a, Hole b) {
    check(positive(band.pitch) && positive(band.width) && band.width <= band.pitch,
          "Invalid bundle pitch or width");
    const double lo = std::max(a.y - a.radius, b.y - b.radius);
    const double hi = std::min(a.y + a.radius, b.y + b.radius);
    if (lo >= hi)
        return;
    // The sum of the two half chords is concave. The maximum divides the
    // transverse offset in the ratio of the radii. Check both adjacent bands.
    const double optimum = std::lerp(a.y, b.y, a.radius / (a.radius + b.radius));
    const double index = std::floor(optimum / band.pitch);
    check(index >= std::numeric_limits<int>::min() && index < std::numeric_limits<int>::max(),
          "Bundle index out of range");
    for (int i : {int(index), int(index) + 1}) {
        const double centre = i * band.pitch;
        const double y = std::clamp(optimum, centre - band.width / 2, centre + band.width / 2);
        if (y > lo && y < hi)
            consider(best, {direction, i, y,
                            std::abs(b.x - a.x) - chord(a.radius, y - a.y) - chord(b.radius, y - b.y)});
    }
}

double field(const Trace& trace, double voltage) {
    return trace.legs.empty() ? 0 : std::abs(voltage) / trace.length_mm;
}
} // namespace

Trace trace(const Weave& w, Hole a, Hole b) {
    check(std::isfinite(w.angle_deg) && positive(a.radius) && positive(b.radius) &&
              std::isfinite(a.x + b.x) && std::isfinite(a.y + b.y) &&
              std::hypot(a.x - b.x, a.y - b.y) > a.radius + b.radius,
          "Invalid or overlapping plated holes");
    const double degrees = std::remainder(w.angle_deg, 360.);
    const double angle = degrees * (std::numbers::pi / 180.);
    // Keep a tangent hole outside the band after an exact quarter turn.
    const double c = std::abs(degrees) == 90 ? 0 : std::cos(angle);
    const double s = std::abs(degrees) == 180 ? 0 : std::sin(angle);
    auto rotate = [&](Hole h) -> Hole { return {c * h.x + s * h.y, c * h.y - s * h.x, h.radius}; };
    a = rotate(a);
    b = rotate(b);
    Trace best;
    direct(best, Direction::warp, w.warp, a, b);
    direct(best, Direction::fill, w.fill, {a.y, a.x, a.radius}, {b.y, b.x, b.radius});
    for (auto [warp, fill] : w.bridges) {
        const double x = fill * w.fill.pitch, y = warp * w.warp.pitch;
        auto turn = [&](Hole h, Hole k, bool reverse) {
            if (std::abs(h.y - y) >= h.radius || std::abs(k.x - x) >= k.radius)
                return;
            Leg p{Direction::warp, warp, y, std::abs(h.x - x) - chord(h.radius, h.y - y)};
            Leg q{Direction::fill, fill, x, std::abs(k.y - y) - chord(k.radius, k.x - x)};
            if (reverse)
                std::swap(p, q);
            consider(best, p, q);
        };
        turn(a, b, false);
        turn(b, a, true);
    }
    return best;
}

Comparison compare(const Weave& w, Hole fixed, Hole original, Hole alternative, double dc_v) {
    check(std::isfinite(dc_v), "Invalid DC bias");
    Comparison out{trace(w, fixed, original), trace(w, fixed, alternative), {}, 0};
    if (!out.original.legs.empty() && !out.alternative.legs.empty())
        out.gain_mm = out.alternative.length_mm - out.original.length_mm;
    out.field_change_v_mm = field(out.alternative, dc_v) - field(out.original, dc_v);
    return out;
}

namespace {
std::vector<size_t> bridge(const Surface& surface, std::vector<double>& age, size_t step,
                           const Observation& o, double dt, double dwell) {
    if (!o.anode || surface.a == Feature::masked || surface.b == Feature::masked)
        return {};
    std::map<size_t, std::vector<size_t>> edges;
    for (size_t i = 0; i < surface.spans.size(); ++i) {
        const auto& span = surface.spans[i];
        if (span.barrier != Barrier::none || span.residue != Residue::ionic)
            continue;
        age[i] = span.wet[step] ? age[i] + dt : 0;
        if (age[i] >= dwell) {
            edges[span.a].push_back(span.b);
            edges[span.b].push_back(span.a);
        }
    }
    const size_t start = *o.anode, end = 1 - start;
    std::vector<size_t> queue{start};
    std::map<size_t, size_t> parent{{start, start}};
    for (size_t i = 0; i < queue.size(); ++i) {
        for (size_t v : edges[queue[i]]) {
            if (!parent.emplace(v, queue[i]).second)
                continue;
            if (v == end) {
                std::vector<size_t> path{end};
                while (path.back() != start)
                    path.push_back(parent.at(path.back()));
                std::reverse(path.begin(), path.end());
                return path;
            }
            queue.push_back(v);
        }
    }
    return {};
}

void internal(const Study& s, Report& out, unsigned workers) {
    out.fibre = trace(s.weave, s.a, s.b);
    const auto& m = s.moisture;
    check(m.schedule.size() == s.mission.size() && !s.interface_nodes.empty() && positive(s.minimum_w) &&
              s.minimum_w <= 1 && s.minimum_tension_mpa >= 0 && std::isfinite(s.minimum_tension_mpa),
          "Missing interface data or threshold");
    check(s.mechanics.unassessed.empty() && s.mechanics.history.size() == s.mission.size() &&
              s.normal_axis < 3,
          "Missing interface stress history");
    for (const auto& material : m.materials)
        check(material.record && named(material.record->material.source), "Missing Item 940 material");
    for (size_t i = 0; i < s.mission.size(); ++i) {
        const auto& p = s.mission[i];
        const auto& c = m.schedule[i];
        check(c.steps == 1 && c.seconds == p.seconds && c.temperature_c == p.temperature_c,
              "Moisture schedule does not match mission");
    }
    const auto result = fem::diffuse(m, workers);
    if (!result.unassessed.empty())
        throw std::invalid_argument(result.unassessed);
    for (size_t node : s.interface_nodes)
        check(std::find(result.interface_nodes.begin(), result.interface_nodes.end(), node) !=
                  result.interface_nodes.end(),
              "Missing glass interface node");
    for (size_t i = 0; i < out.history.size(); ++i) {
        const auto& samples = s.mechanics.history[i].samples;
        check(s.sample < samples.size() && std::isfinite(samples[s.sample].stress[s.normal_axis]),
              "Missing interface stress sample");
    }
    double age = 0;
    auto minimum = [&](const std::vector<double>& wetness) {
        double w = 1;
        for (size_t node : s.interface_nodes)
            w = std::min(w, wetness[node]);
        return w;
    };
    double previous = m.initial.empty() ? 0 : minimum(m.initial);
    for (size_t i = 0; i < out.history.size(); ++i) {
        auto& o = out.history[i];
        o.wetness = minimum(result.history[i].wetness);
        o.tension_mpa = s.mechanics.history[i].samples[s.sample].stress[s.normal_axis];
        if (!i || o.anode != out.history[i - 1].anode)
            age = 0;
        if (!o.anode || std::min(previous, o.wetness) < s.minimum_w ||
            o.tension_mpa < s.minimum_tension_mpa)
            age = 0;
        else
            age += s.mission[i].seconds;
        previous = o.wetness;
        if (age >= s.dwell_s && !out.fibre.legs.empty()) {
            o.field_v_mm = field(out.fibre, s.mission[i].dc_v);
            if (!out.first_caf)
                out.first_caf = i;
        }
    }
}

// For each cause, log H(t) = a + beta * (log(t) - reference).
// Integrate one gamma factor over the sum of the two cumulative hazards.
using Parameters = std::array<double, 4>;
struct Record {
    double x;
    std::optional<Cause> cause;
};
struct Likelihood {
    double value = 0;
    std::vector<double> score = std::vector<double>(4);
    fem::detail::System information{4, 3};
};
Likelihood evaluate(const std::vector<Record>& data, const Parameters& p, double theta) {
    Likelihood fit;
    for (const auto& [x, cause] : data) {
        const double u = p[0] + p[1] * x, v = p[2] + p[3] * x;
        const double h = std::exp(u), k = std::exp(v);
        const double sum = theta * (h + k);
        const double weight = 1 / theta + (cause ? 1 : 0);
        fit.value -= weight * std::log1p(sum);
        if (cause) {
            const size_t j = *cause == Cause::caf ? 0 : 2;
            fit.value += std::log(p[j + 1]) + (j == 0 ? u : v);
            fit.score[j] += 1;
            fit.score[j + 1] += x + 1 / p[j + 1];
            fit.information.at(j + 1, j + 1) += 1 / (p[j + 1] * p[j + 1]);
        }
        const double a = theta * h / (1 + sum), b = theta * k / (1 + sum);
        const Parameters derivative{a, a * x, b, b * x};
        for (size_t i = 0; i < 4; ++i) {
            fit.score[i] -= weight * derivative[i];
            for (size_t j = i; j < 4; ++j) {
                const double second = i / 2 == j / 2 ? derivative[i] * (j % 2 ? x : 1.) : 0;
                fit.information.at(i, j) += weight * (second - derivative[i] * derivative[j]);
            }
        }
    }
    return fit;
}

Interval quantile(double probability, const Parameters& p, double reference, double theta,
                  const fem::detail::System& information) {
    const double target = std::expm1(-theta * std::log1p(-probability)) / theta;
    check(positive(target), "Invalid shared exposure");
    // Bracket the root with the times at which either hazard reaches half
    // the target and the times at which either reaches the full target.
    auto first = [&](double threshold) {
        return std::min((std::log(threshold) - p[0]) / p[1], (std::log(threshold) - p[2]) / p[3]);
    };
    double lo = first(target / 2), hi = first(target);
    for (int i = 0; i < 80; ++i) {
        const double mid = std::midpoint(lo, hi);
        if (std::exp(p[0] + p[1] * mid) + std::exp(p[2] + p[3] * mid) < target)
            lo = mid;
        else
            hi = mid;
    }
    const double x = std::midpoint(lo, hi);
    const double h = std::exp(p[0] + p[1] * x), k = std::exp(p[2] + p[3] * x);
    const double slope = p[1] * h + p[3] * k;
    // Use the implicit log-time derivative and the full joint covariance.
    const std::vector<double> gradient{-h / slope, -x * h / slope, -k / slope, -x * k / slope};
    const auto cov = information.solve(gradient, std::vector<std::optional<double>>(4));
    const double variance = std::inner_product(gradient.begin(), gradient.end(), cov.begin(), 0.);
    const double half = 1.959963984540054 * std::sqrt(variance);
    Interval result{std::exp(reference + x - half), std::exp(reference + x),
                    std::exp(reference + x + half)};
    check(positive(result.lower) && positive(result.upper) && result.lower < result.hours &&
              result.hours < result.upper,
          "Unbounded life interval");
    return result;
}

Life calibrate(const Study& s) {
    const auto& c = s.calibration;
    check(named(s.laminate) && c.laminate == s.laminate, "Missing or different laminate");
    check(named(s.construction) && c.construction == s.construction && c.mission == s.mission,
          "Coupon construction or mission does not match");
    for (size_t i = 0; i < s.mission.size(); ++i)
        for (const auto& face : s.moisture.schedule[i].surfaces)
            check(face.type == fem::Exposure::sealed || face.ambient == s.mission[i].rh,
                  "Coupon humidity does not match the exposed boundary");
    check(named(c.dependence_source) && positive(c.frailty_variance.value_or(0)),
          "Supply measured positive shared frailty variance");
    const double theta = *c.frailty_variance;
    std::vector<Record> data;
    size_t caf = 0, ecm = 0;
    double reference = 0;
    for (const auto& row : c.coupons) {
        check(named(row.lot) && positive(row.hours) && row.right_censored &&
                  (*row.right_censored ? !row.failure
                                       : row.failure == Cause::caf || row.failure == Cause::ecm),
              "Invalid coupon or censor indicator");
        caf += row.failure == Cause::caf;
        ecm += row.failure == Cause::ecm;
        data.push_back({std::log(row.hours), row.failure});
        reference += data.back().x;
    }
    check(caf >= 2 && ecm >= 2, "Too few observed failures for each cause");
    reference /= static_cast<double>(data.size());
    for (auto& r : data)
        r.x -= reference;

    Parameters p{-1, 1, -1, 1};
    auto fit = evaluate(data, p, theta);
    for (int iteration = 0; iteration < 80; ++iteration) {
        const auto step = fit.information.solve(fit.score, std::vector<std::optional<double>>(4));
        const double gain = std::inner_product(step.begin(), step.end(), fit.score.begin(), 0.);
        check(std::isfinite(gain) && gain >= 0, "Invalid likelihood curvature");
        if (gain < 1e-12) {
            const Weibull a{p[1], std::exp(reference - p[0] / p[1])};
            const Weibull b{p[3], std::exp(reference - p[2] / p[3])};
            check(positive(a.eta_hours) && positive(b.eta_hours), "Unbounded Weibull scale");
            return {a, b, quantile(.01, p, reference, theta, fit.information),
                    quantile(.10, p, reference, theta, fit.information)};
        }
        double scale = 1;
        for (;;) {
            check(scale > 1e-12, "No finite Weibull step");
            Parameters trial{};
            for (size_t j = 0; j < 4; ++j)
                trial[j] = p[j] + scale * step[j];
            if (trial[1] > 0 && trial[3] > 0) {
                auto next = evaluate(data, trial, theta);
                if (std::isfinite(next.value) && next.value >= fit.value + .0001 * scale * gain) {
                    fit = std::move(next);
                    p = trial;
                    break;
                }
            }
            scale /= 2;
        }
    }
    throw std::invalid_argument("Weibull fit did not converge");
}
} // namespace

Report assess(const Study& s, unsigned workers) {
    Report out;
    try {
        check(!s.mission.empty() && positive(s.dwell_s), "Missing mission or dwell time");
        double elapsed = 0;
        for (const auto& p : s.mission) {
            check(positive(p.seconds) && p.temperature_c > -273.15 && std::isfinite(p.temperature_c) &&
                      p.rh >= 0 && p.rh <= 1 && std::isfinite(p.dc_v) &&
                      std::isfinite(elapsed + p.seconds) && elapsed + p.seconds > elapsed,
                  "Invalid mission period");
            elapsed += p.seconds;
        }
        for (const auto& span : s.surface.spans)
            if (span.wet.size() != s.mission.size())
                out.ecm_unassessed = "Missing surface history";
        std::vector<double> age(s.surface.spans.size());
        elapsed = 0;
        for (size_t i = 0; i < s.mission.size(); ++i) {
            auto& o = out.history.emplace_back();
            const auto& p = s.mission[i];
            elapsed += p.seconds;
            o.seconds = elapsed;
            if (p.dc_v != 0)
                o.anode = p.dc_v > 0 ? 0 : 1;
            if (!i || o.anode != out.history[i - 1].anode)
                std::fill(age.begin(), age.end(), 0.);
            if (out.ecm_unassessed.empty())
                o.surface_nodes = bridge(s.surface, age, i, o, p.seconds, s.dwell_s);
            if (!out.first_ecm && !o.surface_nodes.empty())
                out.first_ecm = i;
        }
        try {
            internal(s, out, workers);
        } catch (const std::invalid_argument& e) {
            out.caf_unassessed = e.what();
            throw;
        }
        check(out.ecm_unassessed.empty(), "Missing surface history");
        check(out.first_caf && out.first_ecm, "Both paths need an eligible period");
        out.life = calibrate(s);
    } catch (const std::invalid_argument& e) {
        out.unassessed = std::string("MissingCalibration: ") + e.what();
    }
    return out;
}
} // namespace kr::migration
