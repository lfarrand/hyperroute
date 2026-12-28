// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/return_via_repair.hpp"

#include "kr/cross_format.hpp"
#include "kr/via_spans.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

void check_options(const ReturnViaOptions& o) {
    if (!std::isfinite(o.radius_um) || o.radius_um <= 0 || !std::isfinite(o.pitch_um) ||
        o.pitch_um <= 0 || o.radius_um / o.pitch_um > 64 ||
        !std::isfinite(o.missing_via_cost) || o.missing_via_cost < 0 ||
        !std::isfinite(o.plane_gap_cost) || o.plane_gap_cost < 0)
        throw std::invalid_argument("Invalid return via radius, pitch or cost");
}

ReturnReference reference(const Board& b, int layer, const ReturnViaOptions& o) {
    const auto it = o.references.find(layer);
    const int count = static_cast<int>(b.layers.size());
    if (it == o.references.end() || layer < 0 || layer >= count) return {};
    const auto ref = it->second;
    if (ref.layer < 0 || ref.layer >= count || std::abs(ref.layer - layer) != 1 ||
        ref.net < 0 || ref.net >= static_cast<int>(b.nets.size())) return {};
    return ref;
}

bool contains(const Plane& plane, Vec2 p) {
    return point_in_polygon(p, plane.outline, plane.windows);
}

// Keep both contacts on the same copper island. A net name alone cannot show continuity.
const Plane* island(const Board& b, ReturnReference ref, Vec2 p) {
    for (const auto& plane : b.planes)
        if (ref.net >= 0 && plane.layer == ref.layer && plane.net == ref.net && contains(plane, p))
            return &plane;
    return nullptr;
}

bool crosses(Vec2 a, Vec2 b, const std::vector<Vec2>& ring) {
    for (std::size_t i = 0; i < ring.size(); ++i)
        if (segments_intersect(a, b, ring[i], ring[(i + 1) % ring.size()])) return true;
    return false;
}

enum class Support { Solid, Gap, Missing };

Support support(const Board& board, ReturnReference ref, Vec2 a, Vec2 b) {
    // Check each edge. A short slot can be between two sample points.
    bool present = false;
    for (const auto& plane : board.planes) {
        if (ref.net < 0 || plane.layer != ref.layer || plane.net != ref.net || plane.outline.size() < 3)
            continue;
        present = true;
        if (contains(plane, a) && contains(plane, b) && !crosses(a, b, plane.outline) &&
            std::none_of(plane.windows.begin(), plane.windows.end(),
                         [&](const auto& ring) { return crosses(a, b, ring); }))
            return Support::Solid;
    }
    return present ? Support::Gap : Support::Missing;
}

LayerSpan fixed_span(const Board& b, const FixedVia& v) {
    if (v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through)
        return resolve_via_span(b, v);
    return effective_via_span(b, b.vias.at(v.padstack));
}

struct Bridge {
    const Plane* first;
    const Plane* second;

    bool accepts(Vec2 p, LayerSpan span) const {
        return span.contains(first->layer) && span.contains(second->layer) &&
               contains(*first, p) && contains(*second, p);
    }
};

Bridge bridge_at(const Board& b, Vec2 p, int from, int to, const ReturnViaOptions& o) {
    return {island(b, reference(b, from, o), p), island(b, reference(b, to, o), p)};
}

bool connected(const Board& b, const RouteResult& r, const Bridge& bridge, Vec2 p, double radius) {
    if (!bridge.first || !bridge.second || bridge.first->net != bridge.second->net) return false;
    if (bridge.first == bridge.second) return true;
    const int net = bridge.first->net;
    if (net < static_cast<int>(r.nets.size())) {
        for (const auto& v : r.nets[net].vias)
            if (norm(v.pos - p) <= radius && bridge.accepts(v.pos, effective_via_span(b, b.vias.at(v.padstack))))
                return true;
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const auto& v = b.fixed_vias[i];
        if (v.net != net || (i < r.fixed_via_removed.size() && r.fixed_via_removed[i]) ||
            norm(v.pos - p) > radius) continue;
        if (bridge.accepts(v.pos, fixed_span(b, v))) return true;
    }
    return false;
}

std::vector<Vec2> sites(const ReturnViaOptions& o) {
    const int n = static_cast<int>(o.radius_um / o.pitch_um);
    std::vector<Vec2> offsets;
    for (int x = -n; x <= n; ++x) {
        for (int y = -n; y <= n; ++y) {
            const Vec2 d{x * o.pitch_um, y * o.pitch_um};
            if ((x || y) && norm(d) <= o.radius_um) offsets.push_back(d);
        }
    }
    // Try the closest site first. For equal distances prefer greater x, then greater y.
    std::sort(offsets.begin(), offsets.end(), [](Vec2 a, Vec2 b) {
        return std::tuple{dot(a, a), -a.x, -a.y} < std::tuple{dot(b, b), -b.x, -b.y};
    });
    return offsets;
}

double clearance(const Board& b, int net, const RouterOptions& rules) {
    const double c = b.nets.at(net).clearance;
    return std::max(c > 0 ? c : b.default_clearance, rules.min_clearance_um) + rules.clearance_margin_um;
}

// The verifier checks the route and static obstacles. Also protect foreign plane polygons.
bool clear_of_planes(const Board& b, const RouterOptions& rules, int net, LayerSpan span,
                     Vec2 a, Vec2 end, double radius, double drill = 0) {
    for (const auto& plane : b.planes) {
        if (!span.contains(plane.layer) || plane.net == net) continue;
        double need = clearance(b, net, rules);
        if (plane.net >= 0) need = std::max(need, clearance(b, plane.net, rules));
        double limit = radius + need;
        if (drill > 0) limit = std::max(limit, drill / 2 + rules.hole_clearance_um + rules.clearance_margin_um);
        if (dist_segment_shape(a, end, Shape::polygon(plane.outline, plane.windows)) < limit) return false;
    }
    return true;
}

std::string insert_return(const Board& b, RouteResult& r, int signal, const RouterOptions& rules,
                          const Bridge& bridge, Vec2 p, const std::vector<Vec2>& offsets) {
    if (!bridge.first || !bridge.second) return "plane_missing";
    const int net = bridge.first->net;
    if (net == signal || net != bridge.second->net) return "no_legal_site";
    const int id = b.nets[net].via;
    if (id < 0 || id >= static_cast<int>(b.vias.size())) return "no_legal_site";
    const auto& via = b.vias[id];
    const LayerSpan span = effective_via_span(b, via);
    if (!(via.diameter > via.drill && via.drill > 0) || !span.valid(static_cast<int>(b.layers.size())))
        return "no_legal_site";

    bool keepout = false, clearance_failure = false;
    for (Vec2 d : offsets) {
        const Vec2 site = p + d;
        if (!bridge.accepts(site, span) || !b.inside_outline(site)) continue;
        // Keep plane copper around the drill on both layers.
        const auto surrounds = [&](const Plane* plane) {
            return dist_point_polyline_closed(site, plane->outline) > via.drill / 2 &&
                   std::none_of(plane->windows.begin(), plane->windows.end(), [&](const auto& ring) {
                       return dist_point_polyline_closed(site, ring) <= via.drill / 2;
                   });
        };
        if (!surrounds(bridge.first) || !surrounds(bridge.second)) continue;
        const double radius = via.diameter / 2;
        if (std::any_of(b.keepouts.begin(), b.keepouts.end(), [&](const Keepout& k) {
                return (k.kind == Keepout::Kind::All || k.kind == Keepout::Kind::Via) &&
                       (k.layer < 0 || span.contains(k.layer)) && k.allowed_net != net &&
                       dist_point_shape(site, k.shape) <= radius;
            })) {
            keepout = true;
            continue;
        }
        if (clear_of_planes(b, rules, net, span, site, site, radius, via.drill)) {
            auto& vias = r.nets[net].vias;
            vias.push_back({id, site});
            if (verify_routes(b, r, rules).empty()) return {};
            vias.pop_back();
        }
        clearance_failure = true;
    }
    if (keepout && !clearance_failure) return "keepout_blocked";
    if (clearance_failure && !keepout) return "clearance_blocked";
    return "no_legal_site";
}

bool detour(const Board& b, RouteResult& r, int net, const RouterOptions& rules,
            const ReturnViaOptions& o, RoutedWire& w, std::size_t i) {
    const Vec2 a = w.pts[i], end = w.pts[i + 1], d = end - a;
    const double length = norm(d);
    if (length <= kZeroGap) return false;
    const Vec2 normal{-d.y / length, d.x / length};
    const auto ref = reference(b, w.layer, o);
    const auto legal = [&](Vec2 u, Vec2 v) {
        return support(b, ref, u, v) == Support::Solid &&
               clear_of_planes(b, rules, net, {w.layer, w.layer}, u, v, w.width / 2);
    };
    for (int step = 1; step * o.pitch_um <= o.radius_um; ++step) {
        for (int sign : {1, -1}) {
            const Vec2 shift = normal * (sign * step * o.pitch_um);
            const Vec2 u = a + shift, v = end + shift;
            if (!legal(a, u) || !legal(u, v) || !legal(v, end)) continue;
            w.pts.insert(w.pts.begin() + i + 1, {u, v});
            // A branch or a pad can touch the middle of the old segment.
            if (verify_routes(b, r, rules).empty() && check_copper_connected(b, r, net)) return true;
            w.pts.erase(w.pts.begin() + i + 1, w.pts.begin() + i + 3);
        }
    }
    return false;
}

template <class Visit>
void fixed_tracks(const Board& b, const RouteResult& r, int net, Visit visit) {
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i)
        if (b.fixed_wires[i].net == net && (i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]))
            visit(b.fixed_wires[i]);
    for (const auto& part : r.fixed_wire_kept_parts)
        if (part.second.net == net) visit(part.second);
}

// Use the layers that touch the signal via. A through hole can have an unused stub.
std::set<int> contacts(const Board& b, const RouteResult& r, int net, Vec2 p, double radius, LayerSpan span) {
    std::set<int> layers;
    const auto track = [&](const auto& w) {
        if (!span.contains(w.layer)) return;
        for (std::size_t i = 1; i < w.pts.size(); ++i)
            if (dist_point_segment(p, w.pts[i - 1], w.pts[i]) < radius + w.width / 2) layers.insert(w.layer);
    };
    for (const auto& w : r.nets[net].wires) track(w);
    fixed_tracks(b, r, net, track);
    for (const auto& arc : r.nets[net].arcs)
        if (span.contains(arc.layer) && std::min(norm(p - arc.start), norm(p - arc.end)) < radius + arc.width / 2)
            layers.insert(arc.layer);
    for (int id : b.nets[net].pads)
        for (const auto& pad : b.pads[id].copper)
            if (span.contains(pad.layer) && dist_point_shape(p, pad.shape) < radius) layers.insert(pad.layer);
    return layers;
}

}  // namespace

double return_via_cost(const Board& b, const RouteResult& r, Vec2 at, int from, int to,
                       const ReturnViaOptions& o) {
    if (!o.enabled || from == to) return 0;
    check_options(o);
    return connected(b, r, bridge_at(b, at, from, to, o), at, o.radius_um) ? 0 : o.missing_via_cost;
}

double plane_gap_cost(const Board& b, int layer, Vec2 a, Vec2 end, const ReturnViaOptions& o) {
    if (!o.enabled) return 0;
    check_options(o);
    return support(b, reference(b, layer, o), a, end) == Support::Solid ? 0 : o.plane_gap_cost;
}

ReturnViaReport repair_return_vias(const Board& b, RouteResult& route, int net,
                                   const RouterOptions& rules, const ReturnViaOptions& o) {
    ReturnViaReport report;
    if (!o.enabled) return report;
    check_options(o);
    if (net < 0 || net >= static_cast<int>(b.nets.size()) || route.nets.size() != b.nets.size())
        throw std::invalid_argument("Invalid signal net or route size");

    // Do not change the caller's copper if a rule check throws an exception.
    RouteResult r = route;
    const auto offsets = sites(o);
    const auto transition = [&](Vec2 p, int id, LayerSpan span) {
        const auto layers = contacts(b, r, net, p, b.vias.at(id).diameter / 2, span);
        if (layers.size() < 2) return;
        auto from = layers.begin();
        for (auto to = std::next(from); to != layers.end(); from = to++) {
            const Bridge bridge = bridge_at(b, p, *from, *to, o);
            if (connected(b, r, bridge, p, o.radius_um)) continue;
            const auto cause = insert_return(b, r, net, rules, bridge, p, offsets);
            if (cause.empty()) ++report.vias_added;
            else report.remaining.push_back({ReturnFinding::Kind::Transition, p, p, *from, *to, cause});
        }
    };
    for (const auto& v : r.nets[net].vias)
        transition(v.pos, v.padstack, effective_via_span(b, b.vias.at(v.padstack)));
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const auto& v = b.fixed_vias[i];
        if (v.net == net && (i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]))
            transition(v.pos, v.padstack, fixed_span(b, v));
    }
    const auto check_track = [&](const auto& w, RoutedWire* movable) {
        const auto ref = reference(b, w.layer, o);
        for (std::size_t i = 0; i + 1 < w.pts.size(); ++i) {
            const auto state = support(b, ref, w.pts[i], w.pts[i + 1]);
            if (state == Support::Solid) continue;
            if (state == Support::Gap && movable && detour(b, r, net, rules, o, *movable, i)) {
                ++report.detours;
                i += 2;
                continue;
            }
            report.remaining.push_back({ReturnFinding::Kind::PlaneGap, w.pts[i], w.pts[i + 1], w.layer, w.layer,
                                        state == Support::Missing ? "plane_missing" : "detour_blocked"});
        }
    };
    for (auto& w : r.nets[net].wires) check_track(w, &w);
    fixed_tracks(b, r, net, [&](const FixedWire& w) { check_track(w, nullptr); });
    // A later site can also supply an earlier transition.
    if (report.vias_added) {
        std::erase_if(report.remaining, [&](const ReturnFinding& f) {
            return f.kind == ReturnFinding::Kind::Transition &&
                   connected(b, r, bridge_at(b, f.start, f.from_layer, f.to_layer, o), f.start, o.radius_um);
        });
    }
    if (report.vias_added || report.detours) route.nets = std::move(r.nets);
    return report;
}

}  // namespace kr
