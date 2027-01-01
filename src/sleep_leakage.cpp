// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/sleep_leakage.hpp"

#include "scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace kr::sleep_leakage {
namespace {

bool blank(const std::string& s) {
    return s.find_first_not_of(" \t\r\n\v\f") == std::string::npos;
}

bool valid(double x) {
    return std::isfinite(x) && x >= 0;
}

bool matches(const Reference& ref, const Contribution& row) {
    return !blank(ref.source) && ref.part == row.part;
}

struct Interval {
    std::size_t lo, hi;
    double fraction;
};

// Require a strictly increasing axis. Never extrapolate. A single bias
// slice is useful when the specified reverse voltage matches it exactly.
template <class Points, class Axis>
std::optional<Interval> bracket(const Points& points, double x, Axis axis) {
    if (points.empty() || !std::isfinite(x) || x < axis(points.front()) || x > axis(points.back()))
        return {};
    std::size_t hi = 0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double v = axis(points[i]);
        if (!std::isfinite(v) || (i && v <= axis(points[i - 1]))) return {};
        if (v < x) hi = i + 1;
    }
    if (hi == 0) return Interval{0, 0, 0};
    const double left = axis(points[hi - 1]);
    return Interval{hi - 1, hi, (x - left) / (axis(points[hi]) - left)};
}

bool known(Drive drive) {
    return drive == Drive::released || drive == Drive::low || drive == Drive::high;
}

void solve(const Pin& pin, double v, Contribution& row) {
    row.action = "Specify both drive states, both retained pulls and the sleep buffer state.";
    if (!known(pin.active) || !known(pin.sleep) || !pin.buffer_enabled ||
        !pin.up_ohm || !valid(*pin.up_ohm) || !pin.down_ohm || !valid(*pin.down_ohm))
        return;
    const double up = *pin.up_ohm, down = *pin.down_ohm;
    double pull = 0;
    if (pin.sleep == Drive::low) {
        row.pin_v = 0;
        if (up > 0) pull = v / up;
    } else if (pin.sleep == Drive::high) {
        row.pin_v = v;
        if (down > 0) pull = v / down;
    } else if (up > 0 && down > 0) {
        if (!std::isfinite(up + down)) return;
        pull = v / (up + down);
        row.pin_v = v * (down / (up + down));
    } else if (up > 0 || down > 0) {
        row.pin_v = up > 0 ? v : 0;
    }
    if (!valid(pull * 1e6)) return;
    row.pull_ua = pull * 1e6;
    double extra = 0;
    if (*pin.buffer_enabled) {
        row.action = "Define the pin voltage and supply the fitted input buffer curve at this rail voltage.";
        row.source = pin.buffer.source;
        if (!row.pin_v || !matches(pin.buffer, row) || pin.supply_v != v || pin.curve.size() < 2 ||
            std::ranges::any_of(pin.curve, [](auto p) { return !valid(p.input_v) || !valid(p.delta_icc_ua); }))
            return;
        const auto b = bracket(pin.curve, *row.pin_v, [](auto p) { return p.input_v; });
        if (!b) return;
        extra = std::lerp(pin.curve[b->lo].delta_icc_ua, pin.curve[b->hi].delta_icc_ua, b->fraction);
    }
    row.delta_icc_ua = extra;
    row.total_ua = *row.pull_ua + extra;
    row.action = extra > *row.pull_ua ? "Disable the input buffer during sleep."
                                     : "Remove the opposing pull or increase its resistance.";
}

void solve(const Ldo& ldo, double v, Contribution& row) {
    row.source = ldo.curve.source;
    row.action = "Supply pass and ground currents across dropout for this part and load.";
    const auto& points = ldo.points;
    const double threshold = ldo.minimum_regulated_input_v;
    if (!matches(ldo.curve, row) || points.size() < 2 || !valid(threshold) ||
        threshold <= points.front().input_v || threshold > points.back().input_v ||
        std::ranges::any_of(points, [](auto p) {
            return !valid(p.input_v) || !valid(p.pass_ua) || !valid(p.ground_ua);
        }))
        return;
    const auto b = bracket(points, v, [](auto p) { return p.input_v; });
    if (!b) return;
    const auto& left = points[b->lo];
    const auto& right = points[b->hi];
    row.pass_ua = std::lerp(left.pass_ua, right.pass_ua, b->fraction);
    row.ground_ua = std::lerp(left.ground_ua, right.ground_ua, b->fraction);
    row.dropout = v < threshold;
    row.total_ua = *row.pass_ua + *row.ground_ua;
    row.action = *row.ground_ua > *row.pass_ua ? "Select a regulator with lower ground current."
                                               : "Reduce the load on the regulator output.";
}

void solve(const Schottky& d, double, Contribution& row) {
    row.source = d.curve.source;
    row.thermal_source = d.thermal_source;
    row.action = "Supply the reverse current surface and thermal data for the fitted diode.";
    const auto& t = d.junction_c;
    if (!matches(d.curve, row) || blank(d.thermal_source) || !d.reverse_v || !valid(*d.reverse_v) ||
        !d.theta_ja_c_per_w || !valid(*d.theta_ja_c_per_w) || *d.theta_ja_c_per_w == 0 ||
        !d.ambient_c || !d.maximum_junction_c || !std::isfinite(*d.maximum_junction_c) ||
        *d.ambient_c < -273.15 || *d.ambient_c >= *d.maximum_junction_c || t.size() < 2)
        return;
    if (!std::isfinite(*d.ambient_c)) return;
    row.reverse_v = d.reverse_v;
    row.ambient_c = d.ambient_c;
    row.theta_ja_c_per_w = d.theta_ja_c_per_w;
    for (const auto& curve : d.curves) {
        if (!valid(curve.reverse_v) || curve.current_ua.size() != t.size() ||
            !std::ranges::all_of(curve.current_ua, valid))
            return;
    }
    const auto bias = bracket(d.curves, *d.reverse_v, [](const auto& c) { return c.reverse_v; });
    const auto start = bracket(t, *d.ambient_c, [](double c) { return c; });
    if (!bias || !start || t.front() < -273.15) return;
    const auto current = [&](std::size_t i) {
        return std::lerp(d.curves[bias->lo].current_ua[i], d.curves[bias->hi].current_ua[i], bias->fraction);
    };
    const double rise = *d.reverse_v * *d.theta_ja_c_per_w / 1e6;  // K per uA
    // Follow heating from ambient to the first equilibrium. On each segment
    // the heat balance is affine. Solve it directly, even near unity gain.
    for (std::size_t i = std::max<std::size_t>(1, start->hi); i < t.size(); ++i) {
        const double lo = std::max(*d.ambient_c, t[i - 1]);
        const double hi = std::min(*d.maximum_junction_c, t[i]);
        const double width = t[i] - t[i - 1];
        const auto at = [&](double c) { return std::lerp(current(i - 1), current(i), (c - t[i - 1]) / width); };
        const double left = rise * at(lo) - (lo - *d.ambient_c);
        const double right = rise * at(hi) - (hi - *d.ambient_c);
        if (!std::isfinite(left) || !std::isfinite(right)) return;
        if (left == 0 || right <= 0) {
            const double root = left == 0 ? lo : std::lerp(lo, hi, left / (left - right));
            // A truncated curve gives no slope on the hot side of this root.
            if (root == t.back() && root < *d.maximum_junction_c) return;
            double gain = rise * ((current(i) - current(i - 1)) / width);
            // At a knot, either one-sided slope can destroy local stability.
            if (root == t[i] && i + 1 < t.size())
                gain = std::max(gain, rise * ((current(i + 1) - current(i)) / (t[i + 1] - t[i])));
            if (!std::isfinite(gain)) return;
            row.junction_c = root;
            row.loop_gain = gain;
            row.total_ua = at(root);
            row.stability = gain >= 1 ? Verdict::fail : Verdict::pass;
            break;
        }
        if (hi == *d.maximum_junction_c) {
            row.stability = Verdict::fail;  // No equilibrium in the rated range.
            break;
        }
    }
    if (row.stability == Verdict::fail)
        row.action = "Reduce reverse bias or improve heat transfer from the diode.";
    else if (row.stability == Verdict::pass)
        row.action = "Select a diode with lower reverse current at the hot junction.";
}

void solve(const DcLoad& load, double, Contribution& row) {
    row.source = load.source;
    row.action = "Supply a steady current with its source. Exclude charging current.";
    if (!blank(load.source) && load.steady_ua && valid(*load.steady_ua)) {
        row.total_ua = load.steady_ua;
        row.action = "Disconnect this load during sleep.";
    }
}

void solve(const Capacitor& cap, double v, Contribution& row) {
    if (!valid(cap.capacitance_f) || cap.capacitance_f == 0) {
        row.action = "Specify a positive capacitance.";
        return;
    }
    solve(cap.insulation, v, row);
    if (row.total_ua) row.action = "Select a capacitor with lower insulation leakage.";
}

Result assess(const Rail& rail) {
    Result result;
    result.variant = rail.variant;
    result.state = rail.state;
    result.rail = rail.rail;
    auto refuse = [&](const std::string& subject, const std::string& action) {
        result.findings.push_back({"sleep.unassessed", subject, action});
    };
    if (blank(rail.variant) || blank(rail.state) || blank(rail.rail) || !valid(rail.voltage_v) ||
        rail.voltage_v == 0 || rail.branches.empty()) {
        refuse(rail.rail, "Identify the fitted variant, sleep state, live rail voltage and branches.");
        return result;
    }

    result.voltage_v = rail.voltage_v;
    if (rail.budget_ua && valid(*rail.budget_ua)) result.budget_ua = rail.budget_ua;
    result.stability = Verdict::pass;
    std::set<std::string> seen;
    bool complete = true;
    double sum = 0, largest = -1;
    for (const auto& branch : rail.branches) {
        auto& row = result.branches.emplace_back();
        row.name = branch.name;
        row.part = branch.part;
        if (blank(row.name) || blank(row.part) || !seen.insert(row.name).second) {
            row.action = "Identify each fitted branch once with its part number.";
        } else {
            std::visit([&](const auto& model) { solve(model, rail.voltage_v, row); }, branch.model);
        }
        if (row.stability == Verdict::fail) {
            result.stability = Verdict::fail;
            result.findings.push_back({"sleep.thermal_runaway", row.name, row.action});
        } else if (std::holds_alternative<Schottky>(branch.model) && row.stability == Verdict::unassessed &&
                   result.stability != Verdict::fail) {
            result.stability = Verdict::unassessed;
        }
        if (row.total_ua && !valid(*row.total_ua)) {
            row.total_ua.reset();
            row.action = "Check the current units and range.";
        }
        if (!row.total_ua) {
            if (row.stability != Verdict::fail) refuse(row.name, row.action);
            complete = false;
            continue;
        }
        sum += *row.total_ua;
        if (*row.total_ua > largest) {
            largest = *row.total_ua;
            result.dominant = row.name;
            result.action = row.action;
        }
    }
    if (!valid(sum)) refuse(rail.rail, "Check the rail current units and range.");
    if (!complete || !valid(sum)) {
        result.dominant.clear();
        result.action.clear();
        return result;
    }
    result.total_ua = sum;
    if (!result.budget_ua) {
        refuse(rail.rail, "Specify the rail sleep current budget in microamperes.");
    } else if (sum > *result.budget_ua) {
        result.budget = Verdict::fail;
        result.findings.push_back({"sleep.budget_exceeded", result.dominant, result.action});
    } else {
        result.budget = Verdict::pass;
    }
    return result;
}

}  // namespace

std::vector<Result> audit_sleep_leakage(std::span<const Rail> rails, std::size_t workers) {
    if (rails.empty()) return {assess({})};
    std::vector<Result> results(rails.size());
    WorkerPool pool(std::min(workers, rails.size()));
    pool.run(rails.size(), [&](std::size_t, std::size_t i) { results[i] = assess(rails[i]); },
             [] { return false; });
    return results;
}

}  // namespace kr::sleep_leakage
