// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/feedthrough_esl_audit.hpp"

#include "copper_graph.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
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

// Follow only physical contacts. A repeated pad number cannot close the cut.
std::optional<FeedthroughWiring> wiring(const KiCadPcb& pcb, const KiCadFootprint& fp,
                                        const KiCadPad& a, const KiCadPad& b) {
    const bool same_net = a.net_name == b.net_name;
    if (same_net) {
        for (const auto& z : pcb.zones)
            if (z.net_name == a.net_name && !z.is_keepout && z.on_layer(fp.layer) &&
                z.filled_polygons.empty())
                return {};
    }
    for (const auto& part : pcb.footprints)
        if (part.top_level_index >= pcb.root.size()) return {};
    const auto graph = detail::build_copper_graph(pcb);
    std::vector<bool> blocked(graph.nodes.size());
    int start = -1, end = -1;
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& n = graph.nodes[i];
        blocked[i] = n.net != a.net_name && n.net != b.net_name;
        if (n.part < 0 || graph.parts[n.part].footprint != &fp) continue;
        if (norm(n.pos - a.position_um) == 0) start = static_cast<int>(i);
        if (norm(n.pos - b.position_um) == 0) end = static_cast<int>(i);
    }
    if (start < 0 || end < 0) return {};
    const auto connected = [&](int id) {
        const auto& edges = graph.contacts[id];
        return std::any_of(edges.begin(), edges.end(), [&](const auto& e) {
            return e.certain && graph.nodes[e.to].net == graph.nodes[id].net;
        });
    };
    if (!connected(start) || !connected(end)) return {};
    const auto path = detail::search_copper_graph(graph, {}, {start}, &blocked);
    if (path[end].possible < 0) return FeedthroughWiring::ThroughCut;
    if (!same_net || path[end].possible > 0) return {};
    return FeedthroughWiring::NonThroughShunt;
}

// Use the path with the least inductance. Keep its physical length too.
// The strip approximation scales inductance with the number of squares.
struct Tracks {
    struct Edge {
        Point to;
        double squares, length_um;
    };
    std::map<Point, std::vector<Edge>> edges;

    void add(const auto& s) {
        const double length = s.length_um();
        if (!positive(s.width_um) || !positive(length)) return;
        edges[key(s.start_um)].push_back({key(s.end_um), length / s.width_um, length});
        edges[key(s.end_um)].push_back({key(s.start_um), length / s.width_um, length});
    }

    using Cost = std::pair<double, double>;
    std::map<Point, Cost> from(const Shape& pad) const {
        using State = std::pair<Cost, Point>;
        std::priority_queue<State, std::vector<State>, std::greater<>> pending;
        for (const auto& entry : edges)
            if (dist_point_shape({entry.first.first, entry.first.second}, pad) <= kZeroGap)
                pending.emplace(Cost{}, entry.first);
        std::map<Point, Cost> distance;
        while (!pending.empty()) {
            const auto [cost, p] = pending.top();
            pending.pop();
            if (!distance.emplace(p, cost).second) continue;
            for (const auto& e : edges.at(p))
                pending.emplace(Cost{cost.first + e.squares, cost.second + e.length_um}, e.to);
        }
        return distance;
    }
};

// Equal 50 ohm ports. The T's ABCD matrix is [1+ZY, 2Z+Z^2 Y; Y, 1+ZY].
double loss(Complex arm, Complex shunt) {
    // An infinite shunt can give a finite result after division.
    if (!std::isfinite(arm.imag()) || !std::isfinite(shunt.imag()))
        return std::numeric_limits<double>::quiet_NaN();
    const Complex a = 1. + arm / shunt;
    return 20 * std::log10(std::abs(a + (arm * (1. + a) / 50. + 50. / shunt) / 2.));
}
} // namespace

FeedthroughAudit audit_feedthrough(const KiCadPcb& pcb, std::string_view ref, std::string_view ground,
                                   const FeedthroughPart& p, const FeedthroughStack& s, double dc) {
    FeedthroughAudit r;
    r.refusal = "Check the four pads, the line connections and the zone fills.";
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
    const auto topology = wiring(pcb, *fp, *line[0], *line[1]);
    if (!topology) return r;
    r.wiring = *topology;
    if (r.wiring == FeedthroughWiring::NonThroughShunt) r.findings.push_back(kBypassCode);
    r.refusal = "Supply valid part, current and stack data.";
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
        !positive(s.reference_width_mm) || !std::isfinite(s.shared_h) || s.shared_h < 0)
        return r;
    Tracks returns;
    for (const auto& t : pcb.segments)
        if (t.layer == fp->layer && t.net_name == ground) returns.add(t);
    for (const auto& arc : pcb.arcs)
        if (arc.layer == fp->layer && arc.net_name == ground) returns.add(arc);
    const Shape pads[] = {gnd[0]->copper_shape_world(), gnd[1]->copper_shape_world()};
    const std::array paths = {returns.from(pads[0]), returns.from(pads[1])};
    // Count each barrel once. Sum in board coordinate order.
    std::map<Point, std::pair<int, Tracks::Cost>> branches;
    for (const auto& via : pcb.vias) {
        if (via.net_name != ground || !via.spans_layer(fp->layer) || !via.spans_layer(s.return_layer))
            continue;
        const auto pos = key(via.position_um);
        const auto ring = Shape::circle(via.position_um, via.size_um / 2);
        for (int k = 0; k < 2; ++k) {
            Tracks::Cost cost{};
            if (!shapes_connect(ring, pads[k])) {
                const auto it = paths[k].find(pos);
                if (it == paths[k].end()) continue;
                cost = it->second;
            }
            auto [it, added] = branches.emplace(pos, std::pair{k, cost});
            if (!added && cost < it->second.second) it->second = {k, cost};
        }
    }
    double reciprocal = 0;
    for (const auto& entry : branches) {
        const auto& [side, cost] = entry.second;
        const double h = s.via_h + s.stub_h_per_mm * s.reference_width_mm * cost.first;
        if (!positive(h)) return r;
        r.stubs_mm[side].push_back(cost.second / 1000);
        r.branch_h[side].push_back(h);
        reciprocal += 1 / h;
    }
    if (r.stubs_mm[0].empty() || r.stubs_mm[1].empty() || reciprocal < 1 / s.via_h)
        r.findings.push_back(kViaCode);
    if (!positive(reciprocal)) {
        r.refusal = "Check the ground vias and their connections to the return layer.";
        return r;
    }
    r.side_h = 1 / reciprocal;
    std::vector<FeedthroughLoss> sweep;
    for (int mhz = 10; mhz <= 1000; mhz += 10) {
        const double hz = mhz * 1e6, w = 2 * std::numbers::pi * hz;
        const Complex arm(p.arm_ohm, w * p.arm_h);
        const double susceptance = w * p.capacitance_f;
        if (!positive(susceptance)) return r;
        const double xc = -1 / susceptance;
        Complex shunt(p.esr_ohm, xc + w * (p.ground_h + r.side_h));
        if (!cut) shunt += arm / 2.; // tied ends put both arms in parallel in the ground leg
        const Complex series = cut ? arm : Complex{};
        const double isolated = loss(series, shunt);
        const double mounted = loss(series, shunt + Complex(0, w * s.shared_h));
        const double baseline = loss({}, Complex(p.baseline_esr_ohm, xc + w * (p.baseline_esl_h + s.via_h)));
        if (!std::isfinite(mounted + isolated + baseline)) return r;
        sweep.push_back({hz, mounted, baseline, isolated - mounted});
    }
    r.sweep = std::move(sweep);
    r.refusal.clear();
    r.assessed = true;
    return r;
}
} // namespace kr
