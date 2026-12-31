// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/solder_thermal_jumper_audit.hpp"

#include "kr/board.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace kr {
namespace {

bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}

// Read the four sites in board coordinates. Keep one order for sums and ties.
std::optional<std::array<JumperSite, 4>> perimeter_sites(const Board& b, const JumperPerimeter& m) {
    if (m.hot_pad >= b.pads.size() || m.layer < 0 || !std::cmp_less(m.layer, b.layers.size()) ||
        (m.layer != 0 && std::size_t(m.layer) + 1 != b.layers.size()) ||
        m.ground_net < 0 || !std::cmp_less(m.ground_net, b.nets.size()))
        return std::nullopt;
    const auto& hot = b.pads[m.hot_pad];
    if (hot.net < 0 || !std::cmp_less(hot.net, b.nets.size()) || hot.net == m.ground_net ||
        !hot.on_layer(m.layer))
        return std::nullopt;
    const auto& source = b.nets[hot.net];
    const auto& ground = b.nets[m.ground_net];
    if (!valid_length_um(source.clearance) || !valid_length_um(ground.clearance))
        return std::nullopt;
    std::array<JumperSite, 4> ordered{};
    std::array<bool, 4> used{};
    for (const auto& site : m.sites) {
        if (site.sink_pad >= b.pads.size() || !nonnegative(site.spread_k_w)) return std::nullopt;
        const auto& pad = b.pads[site.sink_pad];
        if (pad.net != m.ground_net || !pad.on_layer(m.layer)) return std::nullopt;
        const Vec2 d = pad.pos - hot.pos;
        if (!std::isfinite(d.x) || !std::isfinite(d.y) || (d.x == 0 && d.y == 0)) return std::nullopt;
        const int side = std::abs(d.y) >= std::abs(d.x) ? (d.y > 0 ? 0 : 2) : (d.x > 0 ? 1 : 3);
        if (used[side]) return std::nullopt;
        used[side] = true;
        ordered[side] = site;
        for (const auto& a : hot.copper) {
            if (a.layer != -1 && a.layer != m.layer) continue;
            for (const auto& c : pad.copper) {
                if (c.layer != -1 && c.layer != m.layer) continue;
                const double gap = dist_shape_shape(a.shape, c.shape);
                if (!positive(gap) || gap < std::max(source.clearance, ground.clearance))
                    return std::nullopt;
            }
        }
    }
    return ordered;
}

}  // namespace

std::optional<SolderContactAudit> audit_sac305(PlatedJoint joint, const std::string& object) {
    if (object.empty() || joint.liquidus_c != 217 || joint.ambient_c <= -273.15 ||
        !(joint.tip_c > joint.ambient_c) || !(joint.contact_k_w >= 4 && joint.contact_k_w <= 12) ||
        !nonnegative(joint.spoke_width_mm) || joint.hole_mm + 2 * joint.barrel_plating_mm >= joint.outer_mm)
        return std::nullopt;

    // The plated barrel conducts heat between the two copper masses.
    // Check the temperature at the crossing. A very long dwell can prevent
    // the time search from resolving the first crossing.
    auto solve = [&](double contact) {
        auto sample = joint;
        sample.contact_k_w = contact;
        auto report = solder_audit(sample);
        if (report.liquidus_s) {
            sample.dwell_s = *report.liquidus_s;
            const auto check = solder_audit(sample);
            if (std::abs(check.far_side_c - joint.liquidus_c) > 1e-6) return SolderReport{};
        }
        return report;
    };
    SolderContactAudit result;
    result.nominal_contact_k_w = joint.contact_k_w;
    result.best = solve(4);
    result.nominal = solve(joint.contact_k_w);
    result.worst = solve(12);
    for (const auto* r : {&result.best, &result.nominal, &result.worst}) {
        if (r->status == "unassessed" || !nonnegative(r->relief_penalty_k_w) ||
            r->far_side_c > joint.tip_c)
            return std::nullopt;
    }
    if (result.worst.far_side_c <= joint.ambient_c ||
        result.best.required_tip_c > result.nominal.required_tip_c ||
        result.nominal.required_tip_c > result.worst.required_tip_c)
        return std::nullopt;
    if (result.worst.issues.empty()) return result;

    FindingRecord finding;
    finding.check = "solder_contact";
    finding.object = object;
    finding.severity = "warning";
    if (joint.soldered) {
        finding.code = "assembly.solid_pad_unsolderable";
        finding.measured = result.worst.far_side_c;
        finding.limit = joint.liquidus_c;
        finding.limit_kind = "minimum";
        finding.units = "C";
        finding.message = "The far side stays below liquidus at 12 K/W during the specified dwell.";
    } else {
        finding.code = "thermal.unnecessary_via_relief";
        finding.measured = result.nominal.relief_penalty_k_w;
        finding.units = "K/W";
        finding.message = "The thermal relief restricts heat flow through a via that needs no solder.";
    }
    result.finding = std::move(finding);
    return result;
}

std::vector<PerimeterCooling> advise_aln_perimeter(const Board& b, const JumperPerimeter& m) {
    const auto sites = perimeter_sites(b, m);
    if (!sites || !positive(m.bare_k_w) || !nonnegative(m.common_k_w) || m.sink_c <= -273.15 ||
        (m.max_capacitance_pf && !nonnegative(*m.max_capacitance_pf)))
        return {};

    // Replace the source network at the perimeter with its Norton equivalent.
    // The open circuit rise is power * bare. The series resistance is bare + common.
    const double resistance = m.bare_k_w + m.common_k_w;
    if (!positive(resistance)) return {};
    const double equivalent_w = m.power_w * (m.bare_k_w / resistance);
    const auto& hot = b.nets[b.pads[m.hot_pad].net].name;
    const auto& ground = b.nets[m.ground_net].name;
    constexpr std::array sides{"N", "E", "S", "W"};
    std::vector<PerimeterCooling> out;
    auto assess = [&](unsigned mask, bool wide) {
        const auto& part = wide ? m.wide_0612 : m.small_0603;
        JumperLayout layout{mask == 0 ? "bare" : (wide ? "0612" : "0603"), {}};
        for (std::size_t i = 0; i < sides.size(); ++i) {
            if (!(mask & (1u << i))) continue;
            const double spread = (*sites)[i].spread_k_w;
            if (!positive(part.body_k_w + 2 * part.interface_k_w + spread)) return false;
            layout.name += sides[i];
            layout.bridges.push_back({hot, ground, sides[i], part.body_k_w, part.interface_k_w,
                                      spread, part.capacitance_pf, part.isolation_v});
        }
        auto report = advise_jumpers(m.sink_c, equivalent_w, resistance, m.voltage_v, {layout});
        if (report.status == "unassessed") return false;
        if (report.ranked.empty()) return true;  // The voltage exceeds the isolation rating.
        auto& option = report.ranked.front();
        if (m.max_capacitance_pf && option.total_pf > *m.max_capacitance_pf) return true;

        double transferred = 0;
        for (double q : option.heat_w) {
            if (!positive(q)) return false;
            transferred += q;
        }
        const double hot_c = option.hot_c + transferred * m.common_k_w;
        const double bare_w = (hot_c - m.sink_c) / m.bare_k_w;
        if (!positive(bare_w) || std::abs(bare_w + transferred - m.power_w) > 1e-9 * m.power_w)
            return false;
        out.push_back({std::move(layout), hot_c, option.hot_c, bare_w, option.total_pf,
                       std::move(option.heat_w)});
        return true;
    };
    for (unsigned mask = 0; mask < (1u << sides.size()); ++mask)
        if (!assess(mask, false)) return {};
    for (unsigned i = 0; i < sides.size(); ++i)
        if (!assess(1u << i, true)) return {};
    std::stable_sort(out.begin(), out.end(), [](const auto& x, const auto& y) {
        return x.hot_c < y.hot_c;
    });
    return out;
}

}  // namespace kr
