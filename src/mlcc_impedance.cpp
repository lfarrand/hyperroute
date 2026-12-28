// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mlcc_impedance.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <locale>
#include <numbers>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using Z = std::complex<double>;
constexpr double tau = 2 * std::numbers::pi;

void check(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

bool positive(double value) { return std::isfinite(value) && value > 0; }

void passive(Z z) {
    check(std::isfinite(std::abs(z)) && z.real() >= 0, "Invalid or negative terminal resistance or reactance.");
}

Z pair(std::istream& line, const std::string& format) {
    double a, b;
    check(bool(line >> a >> b) && std::isfinite(a) && std::isfinite(b), "Invalid complex sample.");
    if (format == "RI") return {a, b};
    if (format == "DB") a = std::pow(10., a/20);
    check(a >= 0 && std::isfinite(a), "Invalid scattering magnitude.");
    return std::polar(a, b * (std::numbers::pi/180));
}

Z terminal(std::istream& line, const MlccMeasurement& m, const std::string& format) {
    const auto s11 = pair(line, format);
    if (m.format == MlccFormat::TerminalRX) return s11;
    const auto divide = [](Z numerator, Z denominator) {
        check(std::abs(denominator) > 1e-10, "The S parameter conversion is ill-conditioned.");
        return numerator / denominator;
    };
    if (m.format == MlccFormat::ReflectionS11)
        return m.z0_ohm * divide(1.0 + s11, 1.0 - s11);
    const auto s21 = pair(line, format);
    pair(line, format);  // S12
    pair(line, format);  // S22
    if (m.format == MlccFormat::ShuntS21)
        return 0.5 * m.z0_ohm * divide(s21, 1.0 - s21);
    return 2 * m.z0_ohm * divide(1.0 - s21, s21);
}

Z estimate(const PdnCapacitorBranch& c, double w) {
    check(positive(c.effective_capacitance_f), "Supply the original capacitance.");
    return {c.esr_ohm, w*c.esl_h - 1/(w*c.effective_capacitance_f)};
}

double log_ratio(double high, double low) {
    return std::log1p((high-low)/low);
}
}  // namespace

MlccTable MlccTable::read(std::istream& input, const MlccMeasurement& m) {
    const auto& c = m.condition;
    check(!c.part.empty() && !m.source.empty() && std::isfinite(c.bias_v) && std::isfinite(c.temperature_c)
          && c.temperature_c >= -273.15 && positive(c.ac_rms_v), "Specify the part, source and test conditions.");
    check(m.plane == MlccPlane::PartTerminals &&
          (m.fixture == MlccFixture::Removed || m.fixture == MlccFixture::Direct),
          "Remove the fixture and mount to the part terminals.");
    check(positive(m.max_frequency_ratio) && m.max_frequency_ratio > 1 &&
          std::isfinite(m.uncertainty_ohm) && m.uncertainty_ohm >= 0, "Invalid gap or uncertainty limit.");
    const bool scattering = m.format != MlccFormat::TerminalRX;
    if (scattering) {
        check(m.calibrated && positive(m.z0_ohm) &&
              m.port_order == (m.format == MlccFormat::ReflectionS11 ? "11" : "11 21 12 22"),
              "Specify the calibration, reference impedance and Touchstone port order.");
    }
    MlccTable table(m);
    std::string text, format = "RI";
    double scale = scattering ? 0 : 1;
    while (std::getline(input, text)) {
        text.resize(std::min(text.size(), text.find('!')));
        std::istringstream row(text);
        row.imbue(std::locale::classic());
        row >> std::ws;
        if (row.eof()) continue;
        if (row.peek() == '#') {
            check(scale == 0, "Unexpected option line.");
            for (char& ch : text) ch = std::toupper(ch, std::locale::classic());
            row.str(text);
            char hash;
            std::string units, type, r;
            double z0;
            check(bool(row >> hash >> units >> type >> format >> r >> z0) && type == "S" && r == "R"
                  && z0 == m.z0_ohm && (format == "RI" || format == "MA" || format == "DB"),
                  "Invalid Touchstone options or reference impedance.");
            if (units == "HZ") scale = 1;
            if (units == "KHZ") scale = 1e3;
            if (units == "MHZ") scale = 1e6;
            if (units == "GHZ") scale = 1e9;
            check(scale > 0, "Unknown frequency unit.");
        } else {
            double hz = 0.0;
            check(scale > 0 && bool(row >> hz) && positive(hz*scale), "Invalid frequency or missing options.");
            hz *= scale;
            const auto z = terminal(row, m, format);
            passive(z);
            if (!table.samples_.empty()) {
                const double previous = table.samples_.back().hz;
                check(hz > previous && hz/previous <= m.max_frequency_ratio,
                      "Frequencies must increase without an unresolved gap.");
            }
            table.samples_.push_back({hz, z});
        }
        check((row >> std::ws).eof(), "Unexpected data after the record.");
    }
    check(input.eof() && !input.bad() && table.samples_.size() >= 2, "Incomplete impedance table.");
    return table;
}

Z MlccTable::at(double hz, const MlccCondition& condition) const {
    check(condition == measurement_.condition, "The part or test conditions do not match.");
    check(!samples_.empty() && hz >= samples_.front().hz && hz <= samples_.back().hz,
          "Frequency outside the measured band.");
    const auto hi = std::lower_bound(samples_.begin(), samples_.end(), hz,
                                    [](const auto& s, double f) { return s.hz < f; });
    if (hi->hz == hz) return hi->z;
    const auto& lo = *std::prev(hi);
    const double t = log_ratio(hz, lo.hz)/log_ratio(hi->hz, lo.hz);
    return {std::lerp(lo.z.real(), hi->z.real(), t), std::lerp(lo.z.imag(), hi->z.imag(), t)};
}

namespace detail {
MlccSweep sweep_mlcc(const std::vector<PdnCapacitorBranch>& caps, const MlccTable& table,
                     const MlccAcRequest& q, const std::vector<double>& mode_hz, const MlccSolve& solve) {
    check(q.min_hz < q.max_hz && (!q.target_ohm || positive(*q.target_ohm)), "Invalid AC sweep limits.");
    table.at(q.min_hz, q.condition);
    table.at(q.max_hz, q.condition);
    std::set<std::string> references;
    const PdnCapacitorBranch* part = nullptr;
    for (const auto& cap : caps) {
        check(!cap.reference.empty() && references.insert(cap.reference).second, "Ambiguous capacitor reference.");
        if (cap.reference == q.reference) part = &cap;
    }
    check(part && positive(part->effective_capacitance_f) &&
          std::isfinite(part->mount_r_ohm) && part->mount_r_ohm >= 0 &&
          std::isfinite(part->mount_l_h) && part->mount_l_h >= 0,
          "Supply a capacitor and a known board mount.");

    MlccSweep result;
    result.measurement = table.measurement();
    result.target_ohm = q.target_ohm;
    double radius = result.measurement.uncertainty_ohm;
    for (const auto& s : q.withheld) {
        passive(s.z);
        check(std::abs(s.z) > 0 && (result.errors.empty() || s.hz > result.errors.back().hz),
              "Supply distinct reference frequencies and nonzero impedances.");
        const auto predicted = table.at(s.hz, q.condition);
        check(!std::binary_search(table.samples().begin(), table.samples().end(), s,
                                  [](auto a, auto b) { return a.hz < b.hz; }), "Withhold the reference frequency.");
        const double error = std::abs(predicted - s.z);
        const double old = std::abs(estimate(*part, tau*s.hz) - s.z);
        result.errors.push_back({s.hz, error/std::abs(s.z), old/std::abs(s.z)});
        result.max_table_relative = std::max(result.max_table_relative, result.errors.back().table_relative);
        result.max_rlc_relative = std::max(result.max_rlc_relative, result.errors.back().rlc_relative);
        radius = std::max(radius, error + result.measurement.uncertainty_ohm);
    }
    result.table_improves_estimate = result.max_table_relative < result.max_rlc_relative;
    auto evaluate = [&](double hz) {
        const Z mounted = table.at(hz, q.condition) + Z(part->mount_r_ohm, tau*hz*part->mount_l_h);
        auto [p, diagonal] = solve(hz, mounted);
        p.hz = hz;
        check(std::isfinite(std::abs(p.z)) && std::isfinite(std::abs(p.rlc_z)) &&
              std::isfinite(std::abs(diagonal)), "Invalid AC solution.");
        double largest = -1;
        for (const auto& [ref, current] : p.currents_a) {
            check(std::isfinite(std::abs(current)), "Invalid capacitor current.");
            if (std::abs(current) > largest) {
                largest = std::abs(current);
                p.dominant_capacitor = ref;
            }
        }
        // One diagonal change dZ gives dZin = I^2 dZ / (1 + diagonal dZ) by reciprocity.
        const double margin = 1 - radius*std::abs(diagonal);
        p.uncertainty_ohm = margin > 0 ? radius*std::norm(p.currents_a.at(q.reference))/margin
                                       : std::numeric_limits<double>::infinity();
        if (q.target_ohm) {
            const double delta = std::abs(p.z) - *q.target_ohm;
            p.target = delta > p.uncertainty_ohm ? MlccTarget::Above :
                       delta < -p.uncertainty_ohm ? MlccTarget::Below : MlccTarget::Uncertain;
        }
        return p;
    };

    std::set<double> grid{q.min_hz, q.max_hz};
    auto insert = [&](double hz) {
        if (hz > q.min_hz && hz < q.max_hz) grid.insert(hz);
    };
    for (const auto& s : table.samples()) insert(s.hz);
    for (double hz : mode_hz) insert(hz);
    const double span = std::log(q.max_hz) - std::log(q.min_hz);
    const int steps = static_cast<int>(std::ceil(span * 256 / std::log(10.0)));
    for (int i = 1; i < steps; ++i) insert(std::exp(std::log(q.min_hz) + span*i/steps));
    for (double hz : grid) result.points.push_back(evaluate(hz));

    // Refine extrema before the crossing search. Keep the table knots in the sweep.
    std::vector<MlccPoint> extra;
    for (std::size_t i = 1; i+1 < result.points.size(); ++i) {
        const auto& mid = result.points[i];
        const double left = std::abs(result.points[i-1].z), right = std::abs(result.points[i+1].z);
        const double value = std::abs(mid.z);
        const bool peak = value > left && value >= right;
        if (!peak && !(value < left && value <= right)) continue;
        double a = result.points[i-1].hz, b = result.points[i+1].hz;
        auto best = mid;
        auto better = [peak](const auto& x, const auto& y) {
            return peak ? std::abs(x.z) > std::abs(y.z) : std::abs(x.z) < std::abs(y.z);
        };
        for (int k = 0; k < 40; ++k) {
            auto x = evaluate(std::lerp(a, b, 1.0/3)), y = evaluate(std::lerp(a, b, 2.0/3));
            if (better(x, y)) b = y.hz;
            else a = x.hz;
            if (better(x, best)) best = x;
            if (better(y, best)) best = y;
        }
        if (peak) result.peaks.push_back(best);
        if (grid.insert(best.hz).second) extra.push_back(best);
    }
    result.points.insert(result.points.end(), extra.begin(), extra.end());
    std::sort(result.points.begin(), result.points.end(), [](const auto& a, const auto& b) { return a.hz < b.hz; });
    if (!q.target_ohm) return result;
    const double target = *q.target_ohm;
    for (std::size_t i = 0; i < result.points.size(); ++i) {
        const auto& p = result.points[i];
        if (std::abs(p.z) == target) result.crossings.push_back(p);
        if (!i) continue;
        const auto& prev = result.points[i-1];
        const bool rising = std::abs(prev.z) < target;
        const bool falling = std::abs(prev.z) > target && std::abs(p.z) < target;
        if (!falling && !(rising && std::abs(p.z) > target)) continue;
        double a = prev.hz, b = p.hz;
        for (int k = 0; k < 52; ++k) {
            const double f = std::midpoint(a, b);
            if ((std::abs(evaluate(f).z) < target) == rising) a = f;
            else b = f;
        }
        auto crossing = evaluate(std::midpoint(a, b));
        crossing.target = MlccTarget::Uncertain;
        result.crossings.push_back(crossing);
    }
    return result;
}
}  // namespace detail

MlccSweep sweep_mlcc_pin(const PdnPinNetwork& net, const MlccTable& table, const MlccAcRequest& q) {
    return detail::sweep_mlcc(net.capacitors, table, q, {}, [&](double hz, Z mounted) {
        const double w = tau*hz;
        detail::MlccSolution solution;
        auto& p = solution.point;
        p.rlc_z = evaluate_pdn_network_impedance(net, hz);
        Z other{};
        if (net.vrm.enabled && (net.vrm.r_ohm > 0 || net.vrm.l_h > 0))
            other += 1.0 / Z(net.vrm.r_ohm, w*net.vrm.l_h);
        if (net.plane_capacitance_f > 0)
            other += 1.0 / Z(net.plane_esr_ohm, w*net.plane_esl_h - 1/(w*net.plane_capacitance_f));
        Z z = mounted;
        for (const auto& c : net.capacitors) {
            if (c.reference == q.reference) {
                check(c.path_r_ohm >= 0 && c.path_l_h >= 0, "Invalid board path.");
                z += Z(c.path_r_ohm, w*c.path_l_h);
                continue;
            }
            if (c.effective_capacitance_f <= 0) continue;
            const Z y = 1.0 / (estimate(c, w) + Z(c.path_r_ohm+c.mount_r_ohm, w*(c.path_l_h+c.mount_l_h)));
            other += y;
            p.currents_a.emplace(c.reference, y);
        }
        const Z current = 1.0 / (1.0 + z*other);
        const Z bus = z*current;
        p.z = bus + Z(net.pin_series_r_ohm, w*net.pin_series_l_h);
        for (auto& entry : p.currents_a) entry.second *= bus;
        p.currents_a.emplace(q.reference, current);
        solution.inverse_diagonal = other*current;
        return solution;
    });
}
}  // namespace kr
