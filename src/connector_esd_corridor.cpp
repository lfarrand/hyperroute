// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/connector_esd_corridor.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace kr {
namespace {
bool positive(double value) {
    return value > 0 && std::isfinite(value);
}
} // namespace

ShellStress audit_shell(const ShellConnection& s, int kv) {
    ShellStress r;
    if (!s.traced || (kv != 4 && kv != 8)) return r;
    if (s.direct) {
        r.bond = ShellBond::DirectGround;
        if (s.tabs == 1) r.findings.push_back("emc.shell_single_tab");
        if (!s.tabs || !s.stitching_vias || !positive(s.tab_h) || !positive(s.via_h)) return r;
        r.spike_v = (s.tab_h / s.tabs + s.via_h / s.stitching_vias) * (3.75 * kv / 0.8e-9);
        if (!positive(r.spike_v)) return r;
    } else if (s.bleed_ohm || s.capacitance_f) {
        if (!positive(s.bleed_ohm.value_or(0)) || !positive(s.capacitance_f.value_or(0))) return r;
        r.bond = ShellBond::HybridRC;
        // Delivered charge at 8 kV is 1.17 uC (not all of the gun's initial charge).
        r.residual_v = (kv / 8.0) * 1.17e-6 / *s.capacitance_f;
        r.bleed_s = *s.bleed_ohm * *s.capacitance_f;
        if (!positive(r.residual_v) || !positive(r.bleed_s) || !positive(s.rating_v.value_or(0))) return r;
        if (r.residual_v > *s.rating_v) r.findings.push_back("emc.shell_rc_cap_overvoltage");
    } else {
        r.bond = ShellBond::Floating;
        r.findings.push_back("emc.shell_floating");
        r.assessed = true;
        return r;
    }
    r.injected_a = 3.75 * kv;
    r.assessed = true;
    return r;
}

std::optional<EsdPartition> esd_partition(const EsdSheet& b, EsdCell shell, double current) {
    auto inside = [&](EsdCell p) { return p.x >= 0 && p.y >= 0 && p.x < b.width && p.y < b.height; };
    auto index = [&](EsdCell p) { return p.y * b.width + p.x; };
    if (!positive(current) || !inside(shell) || b.exits.empty() || b.width > 512 || b.height > 512 ||
        b.copper.size() != static_cast<std::size_t>(b.width * b.height) || !b.copper[index(shell)])
        return std::nullopt;
    for (const auto& c : b.sensitive)
        if (!inside(c.first) || !inside(c.last) || c.last.x < c.first.x || c.last.y < c.first.y ||
            !std::isfinite(c.limit_a) || c.limit_a < 0)
            return std::nullopt;
    std::vector<bool> ground(b.copper.size());
    const int source = index(shell);
    for (auto p : b.exits) {
        if (!inside(p) || !b.copper[index(p)] || ground[index(p)] || index(p) == source) return std::nullopt;
        ground[index(p)] = true;
    }
    auto neighbours = [&](int i, auto visit) {
        const int x = i % b.width;
        if (x && b.copper[i - 1]) visit(i - 1);
        if (x + 1 < b.width && b.copper[i + 1]) visit(i + 1);
        if (i >= b.width && b.copper[i - b.width]) visit(i - b.width);
        if (i + b.width < b.width * b.height && b.copper[i + b.width]) visit(i + b.width);
    };
    std::vector<int> active{source};
    std::vector<bool> seen = ground;
    seen[source] = true;
    bool reachable = false;
    for (std::size_t n = 0; n < active.size(); ++n)
        neighbours(active[n], [&](int j) {
            if (ground[j]) reachable = true;
            if (!seen[j]) {
                seen[j] = true;
                active.push_back(j);
            }
        });
    if (!reachable) return std::nullopt;

    // Unit sheet conductance and unit current. A uniform sheet's resistivity
    // cancels in the partition. Fix exit potentials and relax Kirchhoff's law.
    std::vector<double> v(b.copper.size());
    const double omega = 2 / (1 + 3.0 / (b.width + b.height));
    for (int pass = 0; pass < 20000; ++pass) {
        double delta = 0;
        for (int i : active) {
            double sum = (i == source ? 1.0 : 0.0);
            int degree = 0;
            neighbours(i, [&](int j) {
                sum += v[j];
                ++degree;
            });
            const double change = omega * (sum / degree - v[i]);
            v[i] += change;
            delta = std::max(delta, std::abs(change));
        }
        if (delta < 1e-10) break;
        if (pass == 19999) return std::nullopt;
    }
    EsdPartition out;
    for (auto p : b.exits) {
        double flow = 0;
        neighbours(index(p), [&](int j) { flow += v[j]; });
        out.exit_a.push_back(flow * current);
    }
    out.relative_error = std::abs(std::accumulate(out.exit_a.begin(), out.exit_a.end(), 0.0) / current - 1);
    if (!(out.relative_error <= 0.01)) return std::nullopt;
    for (const auto& c : b.sensitive) {
        // Count incoming boundary edges only. Net flux through a passive IC is zero.
        double flow = 0;
        for (int y = c.first.y; y <= c.last.y; ++y)
            for (int x = c.first.x; x <= c.last.x; ++x) {
                const int i = index({x, y});
                if (b.copper[i])
                    neighbours(i, [&](int j) {
                        if (j % b.width < c.first.x || j % b.width > c.last.x || j / b.width < c.first.y ||
                            j / b.width > c.last.y)
                            flow += std::max(0.0, v[j] - v[i]);
                    });
            }
        if (!std::isfinite(flow * current)) return std::nullopt;
        if (flow * current > c.limit_a) out.crossings.push_back(out.courtyard_inflow_a.size());
        out.courtyard_inflow_a.push_back(flow * current);
    }
    return out;
}
} // namespace kr
