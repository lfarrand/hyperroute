// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_feed_poc_audit.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

namespace kr {
namespace {
using C = std::complex<double>;
constexpr double pi = std::numbers::pi;
bool pos(double x) { return std::isfinite(x) && x > 0; }
bool valid(double x) { return std::isfinite(x) && x >= 0; }
using Table = std::vector<std::pair<double, double>>;
bool qualified(const Table& rows, bool bias) {
    double last = -1;
    for (auto [x, y] : rows) {
        if (!valid(x) || x <= last || !(bias ? pos(y) : valid(y))) return false;
        last = x;
    }
    return !rows.empty();
}
double at(const Table& rows, double x) {
    auto it = std::lower_bound(rows.begin(), rows.end(), x, [](auto p, double v) { return p.first < v; });
    if (it == rows.end()) return rows.back().second;
    if (it == rows.begin() || it->first == x) return it->second;
    auto [a, y] = it[-1];
    return std::lerp(y, it->second, (x - a) / (it->first - a));
}
struct Abcd {
    C a, b, c, d;
};
Abcd operator*(Abcd x, Abcd y) {
    return {x.a * y.a + x.b * y.c, x.a * y.b + x.b * y.d, x.c * y.a + x.d * y.c, x.c * y.b + x.d * y.d};
}
struct Ladder {
    std::vector<double> uh;
    double resistance = 0;
    C impedance(const PocEnd& end, double w) const {
        C z = 0;
        for (size_t i = 0; i < uh.size(); ++i) {
            auto& stage = end.coax_to_supply[i];
            C y = 1. / C(stage.esr_ohm, w * uh[i]) + C(0, w * stage.winding_pf * 1e-6);
            if (stage.parallel_damping_ohm) y += 1. / *stage.parallel_damping_ohm;
            z += 1. / y;
        }
        return z;
    }
};
double loss(C g) { return -20 * std::log10(std::max(1e-15, std::abs(g))); }
} // namespace

FeedResult audit_feed(const RfFeed& f) {
    FeedResult r;
    if (f.selector == RfSelector::Switch) {
        if (f.radio_pin.empty() || f.probe_common_pin.empty()) return {};
        if (f.radio_pin != f.probe_common_pin) r.issues.emplace_back("rf.switch_connector_reversed");
    }
    if (f.degree >= 3 && f.selector == RfSelector::None) {
        if (!pos(f.reference_ohm) || !pos(f.antenna_ohm.real()) || !pos(f.connected_ohm.real()) ||
            !pos(f.stub_mm) || !pos(f.effective_er) || !valid(f.stub_loss_db) || !pos(f.low_ghz) ||
            !pos(f.high_ghz) || f.high_ghz < f.low_ghz || !pos(f.connected_efficiency) ||
            f.connected_efficiency > 1)
            return {};
        r.issues.emplace_back("rf.unswitched_antenna_tee");
        C a = f.reference_ohm / f.antenna_ohm, b = f.reference_ohm / f.connected_ohm;
        r.gamma = (1. - a - b) / (1. + a + b);
        r.antenna_power = std::norm(1. + r.gamma) * a.real();
        r.external_power = std::norm(1. + r.gamma) * b.real() * f.connected_efficiency;
        r.reflected_power = std::norm(r.gamma);
        r.notch_ghz = 299.792458 / (4 * f.stub_mm * std::sqrt(f.effective_er));
        if (!pos(r.notch_ghz) || !valid(r.reflected_power) || !pos(r.antenna_power) || !pos(r.external_power))
            return {};
        // Force the odd quarter-wave extrema into the grid, even for narrow notches.
        double odd = 1 + 2 * std::max(0., std::ceil((f.low_ghz / r.notch_ghz - 1) / 2));
        if (odd * r.notch_ghz <= f.high_ghz) r.issues.emplace_back("rf.open_stub_band_notch");
        auto add = [&](double ghz) {
            C y = std::tanh(C(f.stub_loss_db * std::log(10.) / 20, pi / 2 * ghz / r.notch_ghz));
            r.unplugged_power.emplace_back(ghz, 4 * a.real() / std::norm(1. + a + y));
        };
        if (f.high_ghz / r.notch_ghz > 4096) return {};
        for (; odd * r.notch_ghz <= f.high_ghz; odd += 2) add(odd * r.notch_ghz);
        for (int i = 0; i <= 512; ++i) add(std::lerp(f.low_ghz, f.high_ghz, i / 512.));
        std::sort(r.unplugged_power.begin(), r.unplugged_power.end());
    }
    r.status = r.issues.empty() ? "pass" : "fail";
    return r;
}

JumperResult compare_jumper(const JumperComparison& m) {
    JumperResult r;
    if (!pos(m.ghz) || !valid(m.length_cm) || !pos(m.trace_db_cm) || !pos(m.connector_db_sqrt_ghz) ||
        !valid(m.cable_db_cm_sqrt_ghz) || !pos(m.min_ghz) || !pos(m.max_ghz) || m.ghz < m.min_ghz ||
        m.ghz > m.max_ghz) {
        r.issues.emplace_back("rf.unqualified_cable_model");
        return r;
    }
    double root = std::sqrt(m.ghz), saving = m.trace_db_cm - m.cable_db_cm_sqrt_ghz * root;
    if (saving > 0) {
        r.crossover_cm = m.connector_db_sqrt_ghz * root / saving;
        if (!pos(*r.crossover_cm)) return {};
        if (m.length_cm > *r.crossover_cm) r.issues.emplace_back("rf.feedline_exceeds_coax_breakeven");
    }
    if (m.near_ddr) r.issues.emplace_back("rf.near_ddr");
    if (m.near_usb3) r.issues.emplace_back("rf.near_usb3");
    if (m.near_inductor) r.issues.emplace_back("rf.near_inductor");
    r.status = r.issues.empty() ? "pass" : "warning";
    return r;
}

PocReport audit_poc(const PocLink& m) {
    PocReport r;
    r.margin_a = std::numeric_limits<double>::infinity();
    if (!pos(m.supply_v) || !pos(m.required_v) || !valid(m.current_a) || !valid(m.cable_ohm) ||
        !valid(m.cable_delay_ns) || !pos(m.target_ohm) || !pos(m.max_insertion_db) || !pos(m.min_return_db) ||
        !qualified(m.cable_mhz_db, false) || m.bands_mhz.empty())
        return {};
    Ladder src, dst;
    auto prepare = [&](const PocEnd& end, Ladder& ladder) {
        if (end.coax_to_supply.empty() || !pos(end.blocking_nf) || !pos(end.termination_ohm)) return false;
        if (end.block_shorted) r.issues.emplace_back("poc.block_short");
        double last = 0;
        for (auto& s : end.coax_to_supply) {
            auto& curve = s.bias_a_inductance_uh;
            if (!qualified(curve, true) || curve.front().first > m.current_a ||
                curve.back().first < m.current_a || !valid(s.esr_ohm) || !pos(s.winding_pf) ||
                !pos(s.saturation_a) || !valid(s.min_mhz) || !pos(s.max_mhz) ||
                (s.parallel_damping_ohm && !pos(*s.parallel_damping_ohm)))
                return false;
            for (auto [lo, hi] : m.bands_mhz)
                if (lo < s.min_mhz || hi > s.max_mhz) return false;
            double l = at(curve, m.current_a);
            if (l < last) r.issues.emplace_back("poc.reversed_choke");
            last = l;
            ladder.uh.push_back(l);
            ladder.resistance +=
                s.parallel_damping_ohm ? s.esr_ohm / (1 + s.esr_ohm / *s.parallel_damping_ohm) : s.esr_ohm;
            r.margin_a = std::min(r.margin_a, s.saturation_a - m.current_a);
        }
        return true;
    };
    if (!prepare(m.source, src) || !prepare(m.camera, dst)) return {};
    r.dc_v = m.supply_v - m.current_a * (src.resistance + dst.resistance + m.cable_ohm);
    r.margin_v = r.dc_v - m.required_v;
    if (!std::isfinite(r.margin_v)) return {};
    if (r.margin_v < 0) r.issues.emplace_back("poc.voltage_drop");
    if (r.margin_a <= 0) r.issues.emplace_back("poc.saturation");
    const double z1 = m.source.termination_ohm, z2 = m.camera.termination_ohm;
    auto evaluate = [&](double f) {
        double w = 2 * pi * f;
        C a = src.impedance(m.source, w), b = dst.impedance(m.camera, w);
        auto block = [&](const PocEnd& e) {
            return Abcd{1, C(0, e.block_shorted ? 0 : -1000 / (w * e.blocking_nf)), 0, 1};
        };
        C gl(at(m.cable_mhz_db, f) * std::log(10.) / 20, w * m.cable_delay_ns / 1000);
        Abcd cable{std::cosh(gl), z1 * std::sinh(gl), std::sinh(gl) / z1, std::cosh(gl)};
        auto p = block(m.source) * Abcd{1, 0, 1. / a, 1} * cable * Abcd{1, 0, 1. / b, 1} * block(m.camera);
        C sum = p.a * z2 + p.b + p.c * z1 * z2 + p.d * z1;
        return PocPoint{f,
                        std::abs(a),
                        std::abs(b),
                        loss(2 * std::sqrt(z1 * z2) / sum),
                        loss((p.a * z2 + p.b - p.c * z1 * z2 - p.d * z1) / sum),
                        loss((-p.a * z2 + p.b - p.c * z1 * z2 + p.d * z1) / sum)};
    };
    auto isolation = [](PocPoint p) { return std::min(p.source_ohm, p.camera_ohm); };
    size_t covered = 0;
    bool excess_loss = false, mismatch = false;
    auto check_ac = [&](const PocPoint& p) {
        excess_loss |= p.insertion_db > m.max_insertion_db;
        mismatch |= std::min(p.return_db, p.reverse_return_db) < m.min_return_db;
    };
    for (auto [lo, hi] : m.bands_mhz) {
        if (!pos(lo) || !pos(hi) || hi < lo || lo < m.cable_mhz_db.front().first ||
            hi > m.cable_mhz_db.back().first)
            return {};
        // Uniform in log frequency. Refine each local minimum separately
        // so a narrow series cancellation cannot hide between samples.
        int count = lo == hi ? 0 : 4096;
        for (int i = 0; i <= count; ++i) {
            double f = i == 0       ? lo
                       : i == count ? hi
                                    : std::exp(std::lerp(std::log(lo), std::log(hi), double(i) / count));
            auto p = evaluate(std::clamp(f, lo, hi));
            if (!pos(p.source_ohm) || !pos(p.camera_ohm) || !std::isfinite(p.insertion_db) ||
                !std::isfinite(p.return_db) || !std::isfinite(p.reverse_return_db))
                return {};
            check_ac(p);
            r.sweep.push_back(p);
            covered += isolation(p) >= m.target_ohm;
            if (i < 2) continue;
            auto prev = r.sweep.end() - 2;
            if (isolation(*prev) >= isolation(prev[-1]) || isolation(*prev) > isolation(p)) continue;
            double a = prev[-1].mhz, b = f;
            for (int j = 0; j < 32; ++j) {
                double l = std::lerp(a, b, 1. / 3), h = std::lerp(a, b, 2. / 3);
                if (isolation(evaluate(l)) < isolation(evaluate(h)))
                    b = h;
                else
                    a = l;
            }
            auto hole = evaluate(std::midpoint(a, b));
            check_ac(hole);
            if (isolation(hole) < m.target_ohm) r.holes.push_back(hole);
        }
    }
    if (excess_loss) r.issues.emplace_back("poc.insertion_loss");
    if (mismatch) r.issues.emplace_back("poc.return_loss");
    r.coverage = double(covered) / r.sweep.size();
    if (!r.holes.empty()) r.issues.emplace_back("poc.anti_resonance");
    if (covered < r.sweep.size()) r.issues.emplace_back("poc.low_isolation");
    r.status = r.issues.empty() ? "pass" : "fail";
    return r;
}
} // namespace kr
