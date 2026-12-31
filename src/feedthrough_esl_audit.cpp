// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/feedthrough_esl_audit.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <map>
#include <numbers>
#include <queue>

namespace kr {
namespace {
constexpr std::string_view kViaCode = "pdn.three_term_via_starved";
constexpr std::string_view kBypassCode = "pdn.three_term_non_through_plane";
constexpr std::string_view kCurrentCode = "pdn.three_term_dc_current_exceeded";
constexpr std::string_view kDropCode = "pdn.three_term_ir_drop_exceeded";

using Complex = std::complex<double>;
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}
using Point = std::pair<double, double>;
Point key(Vec2 v) {
    return {v.x, v.y};
}

// Follow connected track endpoints on the footprint side. Keep routed
// lengths, including doglegs, and never credit a nearby disconnected via.
struct Tracks {
    std::map<Point, std::vector<std::pair<Point, double>>> edges;
    // Preserve the static type so arcs use their sweep length.
    void add(const auto& s) {
        edges[key(s.start_um)].emplace_back(key(s.end_um), s.length_um());
        edges[key(s.end_um)].emplace_back(key(s.start_um), s.length_um());
    }
    std::map<Point, double> from(const Shape& pad) const {
        using State = std::pair<double, Point>;
        std::priority_queue<State, std::vector<State>, std::greater<>> pending;
        for (const auto& entry : edges)
            if (dist_point_shape({entry.first.first, entry.first.second}, pad) <= kZeroGap)
                pending.emplace(0, entry.first);
        std::map<Point, double> distance;
        while (!pending.empty()) {
            const auto [d, p] = pending.top();
            pending.pop();
            if (!distance.emplace(p, d).second) continue;
            for (const auto& [q, len] : edges.at(p))
                pending.emplace(d + len, q);
        }
        return distance;
    }
};

// Equal 50 ohm ports. The T's ABCD matrix is [1+ZY, 2Z+Z^2 Y; Y, 1+ZY].
double loss(Complex arm, Complex shunt) {
    const Complex a = 1. + arm / shunt;
    return 20 * std::log10(std::abs(a + (arm * (1. + a) / 50. + 50. / shunt) / 2.));
}
} // namespace

FeedthroughAudit audit_feedthrough(const KiCadPcb& pcb, std::string_view ref, std::string_view ground,
                                   const FeedthroughPart& p, const FeedthroughStack& s, double dc) {
    FeedthroughAudit r;
    const KiCadFootprint* fp = nullptr;
    for (const auto& f : pcb.footprints)
        if (f.reference == ref) {
            if (fp) return r;
            fp = &f;
        }
    if (!fp || fp->dnp || fp->pads.size() != 4 || ground.empty() || ref.empty() || fp->layer.empty())
        return r;
    std::vector<const KiCadPad*> gnd, line;
    for (const auto& pad : fp->pads) {
        if (pad.net_name.empty() || !pad.on_layer(fp->layer)) return r;
        (pad.net_name == ground ? gnd : line).push_back(&pad);
    }
    if (gnd.size() != 2 || !positive(norm(gnd[0]->position_um - gnd[1]->position_um)) ||
        !positive(norm(line[0]->position_um - line[1]->position_um)))
        return r;
    const std::string& signal = line[0]->net_name;
    Tracks returns, supply, output;
    auto collect = [&](const auto& track) {
        if (track.layer != fp->layer) return;
        if (track.net_name == ground)
            returns.add(track);
        else if (track.net_name == signal)
            supply.add(track);
        else if (track.net_name == line[1]->net_name)
            output.add(track);
    };
    for (const auto& t : pcb.segments)
        collect(t);
    for (const auto& arc : pcb.arcs)
        collect(arc);

    const auto a = line[0]->copper_shape_world(), b = line[1]->copper_shape_world();
    const auto path = supply.from(a);
    if (signal != line[1]->net_name) {
        // Distinct net names alone do not prove the device is in circuit.
        if (path.empty() || output.from(b).empty()) return r;
    } else {
        bool bypass = false;
        for (const auto& entry : path)
            if (dist_point_shape({entry.first.first, entry.first.second}, b) <= kZeroGap) bypass = true;
        for (const auto& t : pcb.segments)
            if (t.layer == fp->layer && t.net_name == signal &&
                dist_segment_shape(t.start_um, t.end_um, a) <= t.width_um / 2 &&
                dist_segment_shape(t.start_um, t.end_um, b) <= t.width_um / 2)
                bypass = true;
        for (const auto& z : pcb.zones)
            if (z.net_name == signal && !z.is_keepout && z.on_layer(fp->layer)) {
                if (z.filled_polygons.empty()) return r;
                for (const auto& poly : z.filled_polygons)
                    if (poly.layer == fp->layer && point_in_polygon(line[0]->position_um, poly.pts_um) &&
                        point_in_polygon(line[1]->position_um, poly.pts_um))
                        bypass = true;
            }
        if (bypass) {
            r.wiring = FeedthroughWiring::NonThroughShunt;
            r.findings.push_back(kBypassCode);
        } else if (path.empty() || supply.from(b).empty())
            return r;
    }
    if (!positive(p.rated_a) || !positive(p.max_drop_v) || !positive(p.arm_ohm) || !std::isfinite(dc))
        return r;
    const bool cut = r.wiring == FeedthroughWiring::ThroughCut;
    r.drop_v = cut ? std::abs(dc) * 2 * p.arm_ohm : 0;
    if (!std::isfinite(r.drop_v)) return r;
    if (cut && std::abs(dc) > p.rated_a) r.findings.push_back(kCurrentCode);
    if (r.drop_v > p.max_drop_v) r.findings.push_back(kDropCode);
    if (!positive(p.arm_h) || !positive(p.ground_h) || !positive(p.capacitance_f) || !positive(p.esr_ohm) ||
        !positive(p.baseline_esl_h) || !positive(p.baseline_esr_ohm) || s.return_layer.empty() ||
        s.return_layer == fp->layer || !positive(s.via_h) || !positive(s.stub_h_per_mm) ||
        !std::isfinite(s.shared_h) || s.shared_h < 0)
        return r;
    const Shape pads[] = {gnd[0]->copper_shape_world(), gnd[1]->copper_shape_world()};
    const std::array paths = {returns.from(pads[0]), returns.from(pads[1])};
    double reciprocal = 0;
    for (const auto& via : pcb.vias) {
        if (via.net_name != ground || !via.spans_layer(fp->layer) || !via.spans_layer(s.return_layer))
            continue;
        double length = std::numeric_limits<double>::infinity();
        int side = 0;
        for (int k = 0; k < 2; ++k) {
            const auto it = paths[k].find(key(via.position_um));
            if (dist_point_shape(via.position_um, pads[k]) <= kZeroGap) {
                length = 0;
                side = k;
            } else if (it != paths[k].end() && it->second < length) {
                length = it->second;
                side = k;
            }
        }
        if (!std::isfinite(length)) continue;
        r.stubs_mm[side].push_back(length / 1000);
        reciprocal += 1 / (s.via_h + s.stub_h_per_mm * length / 1000);
    }
    if (r.stubs_mm[0].empty() || r.stubs_mm[1].empty() || reciprocal < 1 / s.via_h)
        r.findings.push_back(kViaCode);
    if (!positive(reciprocal)) return r;
    r.side_h = 1 / reciprocal;
    for (int mhz = 10; mhz <= 1000; mhz += 10) {
        const double hz = mhz * 1e6, w = 2 * std::numbers::pi * hz;
        const Complex arm(p.arm_ohm, w * p.arm_h);
        const double xc = -1 / (w * p.capacitance_f);
        Complex shunt(p.esr_ohm, xc + w * (p.ground_h + r.side_h));
        if (!cut) shunt += arm / 2.; // tied ends put both arms in parallel in the ground leg
        const Complex series = cut ? arm : Complex{};
        const double isolated = loss(series, shunt);
        const double mounted = loss(series, shunt + Complex(0, w * s.shared_h));
        const double baseline = loss({}, Complex(p.baseline_esr_ohm, xc + w * (p.baseline_esl_h + s.via_h)));
        if (!std::isfinite(mounted + isolated + baseline)) return r;
        r.sweep.push_back({hz, mounted, baseline, isolated - mounted});
    }
    r.assessed = true;
    return r;
}
} // namespace kr
