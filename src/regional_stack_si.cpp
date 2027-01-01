// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/regional_stack_si.hpp"

#include "aperture_check.hpp"
#include "kr/parallel_runs.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using Point = exact::Point;
using Values = std::map<std::string, double>;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

Point nm(Vec2 p) {
    require(std::abs(p.x) <= 1e9 && std::abs(p.y) <= 1e9, "invalid copper coordinates");
    return {std::llround(p.x * 1000), std::llround(p.y * 1000)};
}

Shape polygon(const FlexRing& ring) {
    std::vector<Vec2> pts;
    for (auto p : ring) pts.push_back({p.x / 1000., p.y / 1000.});
    return Shape::polygon(std::move(pts));
}

void edges(const Shape& shape, auto visit) {
    for (std::size_t i = 0; i < shape.pts.size(); ++i)
        visit(shape.pts[i], shape.pts[(i + 1) % shape.pts.size()]);
}

void intervals(std::vector<double>& cuts, auto visit) {
    std::ranges::sort(cuts);
    for (std::size_t i = 1; i < cuts.size(); ++i)
        if (cuts[i] > cuts[i - 1]) visit(cuts[i - 1], cuts[i]);
}

// Split edges even at vertex contacts. An edge strictly inside the other
// polygon proves overlap. Coincident edges also overlap if their interiors
// lie on the same side (including identical rings in reverse order).
bool penetrates(const Shape& a, const Shape& b) {
    auto winding = [](const Shape& s) {
        double area = 0;
        edges(s, [&](Vec2 p, Vec2 q) { area += cross(p - s.pts.front(), q - s.pts.front()); });
        return area > 0;
    };
    const bool same = winding(a) == winding(b);
    bool hit = false;
    edges(a, [&](Vec2 p, Vec2 q) {
        std::vector<double> cuts{0, 1};
        detail::split_round_boundary(p, q, b, cuts);
        intervals(cuts, [&](double lo, double hi) {
            Vec2 mid = p + (q - p) * ((lo + hi) / 2);
            if (dist_point_polyline_closed(mid, b.pts) > kZeroGap) {
                hit |= point_in_shape(mid, b);
                return;
            }
            edges(b, [&](Vec2 r, Vec2 s) {
                if (exact::crossing(nm(p), nm(q), nm(r), nm(s)) == exact::Crossing::Overlap)
                    hit |= (dot(q - p, s - r) > 0) == same;
            });
        });
    });
    return hit;
}

struct Curve {
    const KiCadSegment& line;
    const KiCadArc* arc;
    Vec2 point(double t) const {
        return arc ? arc->point_at(t) : line.start_um + (line.end_um - line.start_um) * t;
    }
    void split(const Shape& shape, std::vector<double>& cuts) const {
        if (arc) edges(shape, [&](Vec2 a, Vec2 b) { arc->edge_intersections(a, b, cuts); });
        else detail::split_round_boundary(line.start_um, line.end_um, shape, cuts);
    }
    double distance(const Shape& shape) const {
        return arc ? arc->distance_to_shape_um(shape) : dist_segment_shape(line.start_um, line.end_um, shape);
    }
};

bool near_stiffener(const auto& stiffeners, double radius, auto distance) {
    for (const auto& [shape, gap] : stiffeners) {
        bool hit = false;
        edges(shape, [&](Vec2 a, Vec2 b) { hit |= distance(a, b) <= gap + radius + kZeroGap; });
        if (hit) return true;
    }
    return false;
}

}  // namespace

RegionalStackMap::RegionalStackMap(RegionalSidecar sidecar)
    : sidecar_(std::move(sidecar)), model_(StackupModel::from_json(sidecar_.materials_json)), solver_(model_) {
    using namespace rule_json;
    const auto spec = parse_rigid_flex(sidecar_.rigid_flex_json);
    const auto root = parse(sidecar_.bindings_json, {"schema_version", "zones"});
    const auto& bindings = get(root, "zones", Kind::Array).arr_val;
    require(bindings.size() == spec.stackup_zones.size(), "missing regional binding");
    std::set<std::string> ids;
    std::map<std::string, std::string> physical;
    for (const auto& j : bindings) {
        const auto& geometry = spec.stackup_zones[zones_.size()];
        fields(j, {"id", "stack", "kind", "foils", "min_width_um", "impedance_width_um", "via_spans", "surface_plies"});
        RegionalZone z;
        z.id = text(j, "id");
        z.stack = text(j, "stack");
        z.kind = text(j, "kind");
        require(ids.insert(z.id).second && model_.regions.contains(z.stack), "duplicate zone or unknown stack");
        require(z.kind == "transition" || z.kind == (geometry.dielectric_nm ? "flex" : "rigid"),
                "regional kind conflicts with geometry");
        z.boundary = polygon(geometry.polygon_nm);
        for (const auto& prior : zones_)
            require(!penetrates(prior.boundary, z.boundary) && !penetrates(z.boundary, prior.boundary),
                    "overlapping stack regions");

        const auto& mapping = get(j, "foils", Kind::Object).obj_val;
        const auto& stack = model_.regions.at(z.stack).foils;
        require(stack.size() == geometry.copper_layers.size() && mapping.size() == stack.size(),
                "missing copper mappings");
        for (const auto& foil : stack) {
            require(foil.layer == geometry.copper_layers[z.foils.size()] && mapping.contains(foil.layer),
                    "missing or unordered regional layer");
            auto id = text(mapping.at(foil.layer));
            auto [it, inserted] = physical.emplace(id, foil.layer);
            require(inserted || it->second == foil.layer, "physical foil changes board layer");
            z.foils.emplace(foil.layer, id);
        }
        if (geometry.dielectric_nm) {
            double pressed = 0;
            for (const auto& foil : stack)
                for (const auto& ply : foil.below) pressed += ply.count * ply.pressed_um;
            require(std::abs(pressed * 1000 - *geometry.dielectric_nm) <= 0.5, "conflicting flex dielectric");
        }
        z.min_width_um = get(j, "min_width_um", Kind::Number).num_val;
        z.impedance_width_um = get(j, "impedance_width_um", Kind::Number).num_val;
        require(z.min_width_um >= 0 && (z.impedance_width_um == 0 || z.impedance_width_um >= z.min_width_um),
                "invalid regional width");
        for (const auto& span : get(j, "via_spans", Kind::Array).arr_val) {
            require(span.arr_val.size() == 2, "expected two via endpoints");
            auto a = text(span.arr_val.front()), b = text(span.arr_val.back());
            require(a != b && z.foils.contains(a) && z.foils.contains(b), "unknown regional via span");
            z.via_spans.emplace(std::minmax(a, b));
        }
        for (const auto& ply : get(j, "surface_plies", Kind::Array).arr_val) {
            fields(ply, {"kind", "side", "material", "thickness_um"});
            RegionalPly p{text(ply, "kind"), text(ply, "material"), text(ply, "side"),
                          get(ply, "thickness_um", Kind::Number).num_val};
            require((p.kind == "adhesive" || p.kind == "stiffener" || p.kind == "coverlay") &&
                    (p.side == "front" || p.side == "back") && positive(p.thickness_um), "invalid surface ply");
            z.surface_plies.push_back(std::move(p));
        }
        zones_.push_back(std::move(z));
    }
    // An edge not shared by a neighbour borders unmapped space. Split
    // partially shared edges too, so a wide trace cannot overhang a gap.
    for (const auto& z : zones_) {
        edges(z.boundary, [&](Vec2 a, Vec2 b) {
            std::vector<double> cuts{0, 1};
            for (const auto& other : zones_)
                if (&other != &z) detail::split_round_boundary(a, b, other.boundary, cuts);
            intervals(cuts, [&](double lo, double hi) {
                if (at(a + (b - a) * ((lo + hi) / 2)))
                    exposed_edges_.push_back(Shape::capsule(a + (b - a) * lo, a + (b - a) * hi, 0));
            });
        });
    }
    for (const auto& bend : spec.bend_zones) bends_.push_back(polygon(bend.polygon_nm));
    for (const auto& s : spec.stiffeners) stiffeners_.emplace_back(polygon(s.polygon_nm), s.keepout_nm / 1000.);
}

const RegionalZone* RegionalStackMap::at(Vec2 p) const {
    const RegionalZone* owner = nullptr;
    for (const auto& z : zones_) {
        if (dist_point_shape(p, z.boundary) > kZeroGap) continue;
        if (owner) return nullptr;
        owner = &z;
    }
    return owner;
}

RegionalCheck RegionalStackMap::check(const KiCadSegment& s, std::optional<double> hz) const {
    return track(s, nullptr, hz);
}

RegionalCheck RegionalStackMap::check(const KiCadArc& a, std::optional<double> hz) const {
    return track(a, &a, hz);
}

RegionalCheck RegionalStackMap::track(const KiCadSegment& s, const KiCadArc* arc, std::optional<double> hz) const {
    RegionalCheck out;
    auto issue = [&](std::string code, Vec2 p, std::string zone = {}) {
        out.violations.push_back({std::move(code), std::move(zone), s.uuid, s.net_name, s.layer, nm(p), {}});
    };
    const Curve curve{s, arc};
    const double length = arc ? arc->length_um() : s.length_um();
    if (!positive(length) || !positive(s.width_um)) {
        issue("invalid.track", s.start_um);
        return out;
    }
    const double radius = s.width_um / 2;
    if (near_stiffener(stiffeners_, radius, [&](Vec2 a, Vec2 b) {
            return curve.distance(Shape::capsule(a, b, 0));
        })) issue("stiffener.edge", s.start_um);

    if (std::ranges::any_of(exposed_edges_, [&](const Shape& edge) {
            return curve.distance(edge) + kZeroGap < radius;
        })) issue("stackup.unowned", s.start_um);

    std::vector<double> cuts{0, 1};
    std::string physical;
    for (const auto& z : zones_) {
        curve.split(z.boundary, cuts);
        // Include copper overhang, even if both endpoints are in the same
        // region or the editor has already split the track at the seam.
        if (curve.distance(z.boundary) + kZeroGap >= radius) continue;
        auto it = z.foils.find(s.layer);
        if (it == z.foils.end()) issue("stackup.layer", s.start_um, z.id);
        else if (!physical.empty() && physical != it->second) issue("stackup.foil", s.start_um, z.id);
        else physical = it->second;
    }
    intervals(cuts, [&](double lo, double hi) {
        const auto mid = curve.point((lo + hi) / 2);
        auto z = at(mid);
        if (!z) {
            issue("stackup.unowned", mid);
            return;
        }
        if (!z->foils.contains(s.layer)) return;
        if (s.width_um + kZeroGap < z->min_width_um ||
            (z->impedance_width_um && std::abs(s.width_um - z->impedance_width_um) > kZeroGap))
            issue("stackup.width", mid, z->id);
        if (!out.pieces.empty() && out.pieces.back().zone == z->id && out.pieces.back().end_fraction == lo) {
            out.pieces.back().end_fraction = hi;
            out.pieces.back().length_um += length * (hi - lo);
        } else {
            out.pieces.push_back({s.uuid, s.layer, z->id, z->foils.at(s.layer), lo, hi, length * (hi - lo),
                                  {}, {}, {}, {}, {}});
        }
    });
    if (!hz) return out;
    for (auto& piece : out.pieces) {
        const auto& zone = *std::ranges::find(zones_, piece.zone, &RegionalZone::id);
        const auto& foils = model_.regions.at(zone.stack).foils;
        const auto it = std::ranges::find(foils, s.layer, &StackupFoil::layer);
        if (it != foils.begin()) piece.reference_layers.push_back((it - 1)->layer);
        if (it + 1 != foils.end()) piece.reference_layers.push_back((it + 1)->layer);
        for (const auto& layer : piece.reference_layers) piece.reference_foils.push_back(zone.foils.at(layer));
        const auto geometry = piece.reference_layers.size() == 1 ? LineGeometry::Microstrip
                                                                 : LineGeometry::AsymmetricStripline;
        try {
            const auto estimate = solver_.solve({zone.stack, s.layer, geometry, *hz, s.width_um});
            piece.impedance_ohm = estimate.impedance_ohm;
            piece.delay_ps = estimate.delay.ps_per_mm * piece.length_um / 1000;
        } catch (const std::invalid_argument& e) {
            piece.unassessed = e.what();
        }
    }
    return out;
}

RegionalCheck RegionalStackMap::land(const Shape& shape, Vec2 pos, const std::string& id,
                                     const std::string& net, const std::vector<std::string>& layers,
                                     const KiCadVia* via) const {
    RegionalCheck out;
    const auto* z = at(pos);
    auto issue = [&](std::string code, std::string layer = {}) {
        out.violations.push_back({std::move(code), z ? z->id : "", id, net, std::move(layer), nm(pos), {}});
    };
    for (const auto& bend : bends_)
        if (dist_shape_shape(shape, bend) <= kZeroGap) issue(via ? "bend.via" : "bend.pad");
    auto gap = [&](Vec2 a, Vec2 b) { return dist_segment_shape(a, b, shape); };
    if (near_stiffener(stiffeners_, 0, gap)) issue("stiffener.edge");
    if (!z) {
        issue("stackup.unowned");
        return out;
    }
    bool straddles = false;
    edges(z->boundary, [&](Vec2 a, Vec2 b) { straddles |= gap(a, b) <= kZeroGap; });
    if (straddles) issue("stackup.straddle");
    for (const auto& layer : layers)
        if (!z->foils.contains(layer)) issue("stackup.layer", layer);
    if (via) {
        const auto& foils = model_.regions.at(z->stack).foils;
        std::vector<std::string> expected;
        for (const auto& f : foils) {
            if (expected.empty() && f.layer != via->start_layer && f.layer != via->end_layer) continue;
            expected.push_back(f.layer);
            if (expected.size() > 1 && (f.layer == via->start_layer || f.layer == via->end_layer)) break;
        }
        const bool full = layers.size() == foils.size();
        const bool outer = !layers.empty() &&
                           (layers.front() == foils.front().layer || layers.back() == foils.back().layer);
        const bool valid_type = (via->via_type == "through" && full) ||
                                (via->via_type == "blind" && !full) ||
                                (via->via_type == "buried" && !outer) ||
                                (via->via_type == "micro" && layers.size() == 2);
        if (!valid_type || !positive(via->size_um) || !positive(via->drill_um) ||
            via->drill_um >= via->size_um || !via->padstack_raw.empty() ||
            !z->via_spans.contains(std::minmax(via->start_layer, via->end_layer)) || layers != expected)
            issue("stackup.span");
    }
    return out;
}

RegionalCheck RegionalStackMap::check(const KiCadVia& v) const {
    const auto copper = Shape::circle(v.position_um, std::max(v.size_um, v.drill_um) / 2);
    return land(copper, v.position_um, v.uuid, v.net_name, v.span_layers, &v);
}

RegionalCheck RegionalStackMap::check(const KiCadPad& p) const {
    return land(p.copper_shape_world(), p.position_um, p.uuid, p.net_name, p.copper_layers, nullptr);
}

namespace {

struct PathTotals {
    double length = 0, delay = 0, slowest_ps_per_um = 0;
    Vec2 end;
    std::string layer;
};

struct Screen {
    const KiCadPcb& pcb;
    const SiRules& rules;
    SiReport report;
    std::map<std::string, PathTotals> totals;

    void add_diag(const std::string& code, const std::string& net, const std::string& subject,
                  const std::string& layer, Vec2 p, double measured, double limit, std::string units,
                  std::string evidence, Values values = {}) {
        const auto point = nm(p);
        // Length prefixes keep user-supplied names containing separators distinct.
        std::string id = code;
        for (auto field : {&net, &subject, &layer})
            id += "/" + std::to_string(field->size()) + "/" + *field;
        if (code == "unassessed") id += "/" + evidence;
        id += "/" + std::to_string(point.x) + "/" + std::to_string(point.y);
        report.findings.push_back({std::move(id), code, net, subject, layer, point, measured, limit,
                                   std::move(units), std::move(evidence), std::move(values)});
    }

    void unknown(const std::string& net, const std::string& reason, Vec2 p = {}, const std::string& id = {}) {
        report.status = "unassessed";
        add_diag("unassessed", net, id, {}, p, 0, 0, {}, reason);
    }

    void planes(const Curve& curve, const RegionalPiece& piece, const SiPath& path) {
        const auto& net = curve.line.net_name;
        for (const auto& ref : piece.reference_layers) {
            std::vector<Shape> fills;
            std::vector<double> cuts{0, 1};
            for (const auto& zone : pcb.zones) {
                if (zone.net_name != path.reference_net || zone.is_keepout) continue;
                for (const auto& fill : zone.filled_polygons) {
                    if (fill.layer != ref || fill.pts_um.size() < 3 || fill.is_island) continue;
                    fills.push_back(Shape::polygon(fill.pts_um));
                    curve.split(fills.back(), cuts);
                }
            }
            if (fills.empty()) {
                unknown(net, "missing reference fill on " + ref, curve.point(piece.start_fraction), piece.element);
                continue;
            }
            intervals(cuts, [&](double a, double b) {
                auto lo = std::max(a, piece.start_fraction), hi = std::min(b, piece.end_fraction);
                if (hi <= lo) return;
                auto mid = curve.point((lo + hi) / 2);
                if (std::ranges::none_of(fills, [&](const Shape& f) { return point_in_shape(mid, f); }))
                    add_diag("return_split", net, piece.element, ref, mid,
                             piece.length_um * (hi - lo) / (piece.end_fraction - piece.start_fraction), 0, "um",
                             "uncovered return path on " + path.reference_net);
            });
        }
    }

    void path(const std::string& net, const SiPath& constraint) {
        if (!rules.stack) return unknown(net, "missing stackup");
        if (!positive(rules.frequency_hz)) return unknown(net, "invalid frequency");
        if (net.empty()) return unknown(net, "missing signal net");
        if (constraint.reference_net.empty() || constraint.reference_net == net)
            return unknown(net, "missing or invalid reference net");
        if (!positive(constraint.target_ohm) || !nonnegative(constraint.tolerance_ohm))
            return unknown(net, "missing or invalid impedance target or tolerance");
        if (!positive(constraint.load_ohm)) return unknown(net, "missing or invalid load termination");
        if (!positive(constraint.edge_ps)) return unknown(net, "missing or invalid edge time");
        if (!(constraint.max_abs_gamma >= 0 && constraint.max_abs_gamma <= 1))
            return unknown(net, "invalid reflection limit");

        std::map<Point, std::vector<Curve>> endpoints;
        std::set<std::string> remaining;
        auto insert = [&](Curve c) {
            if (c.line.net_name != net) return;
            if (c.line.uuid.empty() || !remaining.insert(c.line.uuid).second)
                return unknown(net, "missing or duplicate routed ID");
            endpoints[nm(c.line.start_um)].push_back(c);
            endpoints[nm(c.line.end_um)].push_back(c);
        };
        for (const auto& s : pcb.segments) insert({s, nullptr});
        for (const auto& a : pcb.arcs) insert({a, &a});
        auto pos = nm(constraint.driver_um);
        if (remaining.empty() || endpoints[pos].size() != 1)
            return unknown(net, "missing or ambiguous driver path", constraint.driver_um);

        PathTotals total;
        std::optional<RegionalPiece> prior;
        while (!remaining.empty()) {
            const Curve* next = nullptr;
            for (const auto& c : endpoints[pos]) {
                if (!remaining.contains(c.line.uuid)) continue;
                if (next) return unknown(net, "branched path", total.end);
                next = &c;
            }
            if (!next) return unknown(net, "disconnected path", total.end);
            // Use the driver direction for all cuts. A save can reverse the endpoints.
            KiCadArc reversed;
            const bool reverse = nm(next->line.end_um) == pos;
            if (reverse) {
                if (next->arc) reversed = *next->arc;
                else static_cast<KiCadSegment&>(reversed) = next->line;
                std::swap(reversed.start_um, reversed.end_um);
            }
            const Curve oriented{reverse ? reversed : next->line,
                                 reverse && next->arc ? &reversed : next->arc};
            const auto& s = oriented.line;
            remaining.erase(s.uuid);
            total.end = s.end_um;
            total.layer = s.layer;
            if (prior && prior->layer != s.layer &&
                std::ranges::none_of(pcb.vias, [&](const auto& via) {
                    return via.net_name == net && nm(via.position_um) == pos &&
                           via.spans_layer(prior->layer) && via.spans_layer(s.layer);
                })) return unknown(net, "layer change without via", s.start_um, s.uuid);
            pos = nm(total.end);
            const auto result = oriented.arc ? rules.stack->check(*oriented.arc, rules.frequency_hz)
                                             : rules.stack->check(s, rules.frequency_hz);
            for (const auto& issue : result.violations)
                if (issue.code != "stackup.width" && issue.code != "stiffener.edge")
                    return unknown(net, issue.code, s.start_um, s.uuid);
            for (const auto& piece : result.pieces) {
                const auto p = oriented.point(piece.start_fraction);
                if (!piece.impedance_ohm) return unknown(net, piece.unassessed, p, s.uuid);
                const double z = *piece.impedance_ohm;
                total.length += piece.length_um;
                total.delay += *piece.delay_ps;
                total.slowest_ps_per_um = std::max(total.slowest_ps_per_um, *piece.delay_ps / piece.length_um);
                planes(oriented, piece, constraint);
                if (std::abs(z - constraint.target_ohm) > constraint.tolerance_ohm)
                    add_diag("impedance", net, s.uuid, s.layer, p, z, constraint.target_ohm, "ohm",
                             piece.zone, {{"tolerance_ohm", constraint.tolerance_ohm}, {"width_um", s.width_um}});
                if (prior) {
                    const double before = *prior->impedance_ohm;
                    const double gamma = (z - before) / (z + before);
                    const bool changed = prior->reference_foils != piece.reference_foils;
                    if (changed || std::abs(gamma) > constraint.max_abs_gamma)
                        add_diag("impedance_step", net, s.uuid, s.layer, p, gamma, constraint.max_abs_gamma, "ratio",
                                 changed ? "reference transition" : "signed reflection toward load",
                                 {{"from_ohm", before}, {"to_ohm", z}});
                }
                prior = piece;
            }
        }
        if (!prior) return unknown(net, "missing signal foil");
        const double z = *prior->impedance_ohm;
        const double gamma = (constraint.load_ohm - z) / (constraint.load_ohm + z);
        if (std::abs(gamma) > constraint.max_abs_gamma)
            add_diag("termination", net, prior->element, total.layer, total.end, gamma, constraint.max_abs_gamma,
                     "ratio", "signed load reflection", {{"from_ohm", z}, {"to_ohm", constraint.load_ohm}});
        totals.emplace(net, total);
        for (const auto& v : pcb.vias)
            if (v.net_name == net) stub(v, constraint, endpoints[nm(v.position_um)]);
    }

    void stub(const KiCadVia& v, const SiPath& path, const std::vector<Curve>& contacts) {
        const auto& map = *rules.stack;
        if (!map.check(v).legal() || v.backdrill_size_um || contacts.empty())
            return unknown(v.net_name, "unknown via span, contacts or backdrill", v.position_um, v.uuid);
        const auto& stack = map.materials();
        const auto& foils = stack.regions.at(map.at(v.position_um)->stack).foils;
        double delay = 0, first = -1, last = -1;
        // Sum one-way propagation through each pressed dielectric. The longest
        // open end sets the lowest quarter-wave resonance.
        for (const auto& foil : foils) {
            if (!v.spans_layer(foil.layer)) continue;
            for (const auto& c : contacts) {
                if (c.line.layer != foil.layer) continue;
                if (first < 0) first = delay;
                last = delay;
            }
            if (foil.layer == v.span_layers.back()) break;
            for (const auto& ply : foil.below) {
                try {
                    const double dk = stack.library.sample(ply.material, rules.frequency_hz).dk();
                    delay += ply.pressed_um * ply.count * std::sqrt(dk) / 299.792458;
                } catch (const std::invalid_argument& e) {
                    return unknown(v.net_name, e.what(), v.position_um, v.uuid);
                }
            }
        }
        if (first < 0) return unknown(v.net_name, "missing via contact", v.position_um, v.uuid);
        const double stub_ps = std::max(first, delay - last);
        if (stub_ps <= 0) return;
        const double hz = 0.25e12 / stub_ps, knee = 0.5e12 / path.edge_ps;
        if (hz <= knee)
            add_diag("via_stub", v.net_name, v.uuid, v.start_layer, v.position_um, hz, knee, "Hz",
                     "quarter-wave resonance below edge knee", {{"stub_ps", stub_ps}, {"edge_ps", path.edge_ps}});
    }

    ParallelRunReport parallel(double gap) const {
        ParallelRunAuditOptions options;
        options.geometry_only = true;
        options.same_layer_max_gap_um = gap;
        options.min_reported_length_um = 0;
        return audit_parallel_runs(pcb, nullptr, options);
    }

    void neighbours() {
        if (!nonnegative(rules.parallel_gap_um) || !nonnegative(rules.max_parallel_um))
            return unknown({}, "invalid parallel limits");
        const auto layers = pcb.copper_layer_names();
        auto mapped = [&](const auto& s) { return std::ranges::find(layers, s.layer) != layers.end(); };
        if (!std::ranges::all_of(pcb.segments, mapped) || !std::ranges::all_of(pcb.arcs, mapped))
            return unknown({}, "missing board layer mapping");
        std::map<double, ParallelRunReport> cache;
        auto runs_at = [&](double gap) -> const ParallelRunReport& {
            auto [it, fresh] = cache.try_emplace(gap);
            if (fresh) it->second = parallel(gap);
            return it->second;
        };
        const auto& runs = runs_at(rules.parallel_gap_um);
        for (const auto& pair : runs.pairs) {
            const auto& a = pair.net_a;
            const auto& b = pair.net_b;
            if (std::ranges::any_of(rules.pairs, [&](const SiPair& dp) {
                    return std::minmax(dp.positive, dp.negative) == std::minmax(a, b);
                })) continue;
            const auto length = pair.total_same_layer_length_um;
            if (length <= rules.max_parallel_um) continue;
            const auto& witness = *std::ranges::find(pair.by_layer, true, &ParallelRunLayerBreakdown::same_layer);
            for (const auto* victim : {&a, &b}) {
                if (!rules.paths.contains(*victim)) continue;
                const auto& aggressor = *victim == a ? b : a;
                Values data{{"gap_um", witness.min_gap_um}, {"gap_limit_um", rules.parallel_gap_um}};
                // Passive quasi-TEM coupling has |kC|, |kL| <= 1. Scale the
                // matched-line NEXT ceiling by the linear ramp overlap only
                // when the aggressor's own delay and rise time are known.
                double bound = 0.5;
                if (totals.contains(aggressor)) {
                    const double rise = rules.paths.at(aggressor).edge_ps;
                    data["edge_ps"] = rise;
                    bound *= std::min(1., 2 * length * totals.at(aggressor).slowest_ps_per_um / rise);
                }
                data["matched_next_bound"] = bound;
                add_diag("parallel_run", *victim, aggressor, witness.layer_a, witness.witness_pos_um,
                         length, rules.max_parallel_um, "um", "matched linear-ramp NEXT upper bound", data);
            }
        }
        for (const auto& dp : rules.pairs) {
            const auto& a = dp.positive;
            const auto& b = dp.negative;
            if (a == b || !totals.contains(a) || !totals.contains(b) || !nonnegative(dp.gap_um) ||
                !nonnegative(dp.max_uncoupled_um) || !nonnegative(dp.max_skew_ps)) {
                unknown(a, "invalid or unassessed differential pair", {}, b);
                continue;
            }
            double coupled = 0;
            const auto& matches = runs_at(dp.gap_um);
            for (const auto& pair : matches.pairs)
                if (std::minmax(a, b) == std::minmax(pair.net_a, pair.net_b))
                    coupled = pair.total_same_layer_length_um;
            const auto& p = totals.at(a);
            const auto& n = totals.at(b);
            const double uncoupled = std::max(p.length, n.length) - coupled;
            if (uncoupled > dp.max_uncoupled_um)
                add_diag("uncoupled", a, b, p.layer, p.end, uncoupled, dp.max_uncoupled_um, "um",
                         "longer leg outside pair gap", {{"gap_um", dp.gap_um}});
            const auto skew = std::abs(p.delay - n.delay);
            if (skew > dp.max_skew_ps)
                add_diag("skew", a, b, p.layer, p.end, skew, dp.max_skew_ps, "ps", "trace flight-time difference");
        }
    }
};

}  // namespace

SiReport screen_routed_si(const KiCadPcb& board, const SiRules& rules) {
    Screen screen{board, rules, {rules.revision, "screening_clear", {}}, {}};
    if (rules.paths.empty()) screen.unknown({}, "no constrained paths");
    for (const auto& [net, constraint] : rules.paths) screen.path(net, constraint);
    if (!rules.paths.empty()) screen.neighbours();
    auto& report = screen.report;
    std::ranges::sort(report.findings);
    if (!report.findings.empty() && report.status != "unassessed") report.status = "findings";
    return std::move(report);
}

std::string format_si_json(const SiReport& report) {
    using detail::plot_json_string;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << R"({"revision":)" << report.revision
        << R"(,"status":)" << plot_json_string(report.status) << R"(,"findings":[)";
    for (const auto& f : report.findings) {
        if (&f != &report.findings.front()) out << ',';
        out << R"({"classification":)" << plot_json_string(f.classification) << R"(,"id":)" << plot_json_string(f.id)
            << R"(,"code":)" << plot_json_string(f.code) << R"(,"net":)" << plot_json_string(f.net)
            << R"(,"subject":)" << plot_json_string(f.subject) << R"(,"layer":)" << plot_json_string(f.layer)
            << R"(,"x_nm":)" << f.position_nm.x << R"(,"y_nm":)" << f.position_nm.y
            << R"(,"measured":)" << f.measured << R"(,"limit":)" << f.limit
            << R"(,"units":)" << plot_json_string(f.units) << R"(,"evidence":)" << plot_json_string(f.evidence)
            << R"(,"values":{)";
        bool comma = false;
        for (const auto& [name, value] : f.values) {
            if (comma) out << ',';
            out << plot_json_string(name) << ':' << value;
            comma = true;
        }
        out << "}}";
    }
    out << "]}";
    return out.str();
}

}  // namespace kr
