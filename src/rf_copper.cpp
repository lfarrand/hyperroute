// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "rf_copper.hpp"

#include "board_shapes.hpp"

#include <bit>
#include <set>

namespace kr::rf {

using Mask = detail::CopperLayerMask;
using Type = detail::CopperObjectType;

KiCadPcb refill(const ZoneRefillInput& input, std::string board, const ZoneRefillRunner& runner) {
    ZoneRefillPreview preview({board, input.project, input.rules});
    auto result = preview.begin().run(runner);
    require(preview.apply(result), result.reason());
    for (const auto* faults : {&result.refilled().violations, &result.refilled().opens})
        if (!faults->empty()) throw std::invalid_argument("RF copper: " + *faults->begin());
    // Do not accumulate white space at the old fill records on each regeneration.
    if (result.changed_zones().empty() && result.saved().violations.empty() && result.saved().opens.empty())
        return read_kicad_pcb(board);
    return *preview.electrical_board();
}

Copper::Copper(const KiCadPcb& pcb)
    : board(pcb), graph(detail::build_copper_graph(pcb)), contours(detail::density_contours(pcb)),
      anchored(graph.nodes.size()) {
    require(!contours.empty() && graph.layer_names.size() <= 64, "Check the board outline and layers.");
    // Follow only certain physical contacts from real pads. Do not use a zone
    // outline, a logical net label or a possible contact as a return path.
    std::vector<std::size_t> queue;
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& node = graph.nodes[i];
        if (node.type == Type::Pad && !node.net.empty()) {
            anchored[i] = true;
            queue.push_back(i);
        }
    }
    for (std::size_t k = 0; k < queue.size(); ++k) {
        const auto i = queue[k];
        for (const auto& link : graph.contacts[i]) {
            const auto j = static_cast<std::size_t>(link.to);
            if (link.certain && link.part < 0 && !anchored[j] && graph.nodes[i].net == graph.nodes[j].net) {
                anchored[j] = true;
                queue.push_back(j);
            }
        }
    }
}

Mask Copper::mask(const std::string& layer) const {
    const auto& names = graph.layer_names;
    auto it = std::find(names.begin(), names.end(), layer);
    require(it != names.end(), "Unknown copper layer " + layer);
    return Mask{1} << (it - names.begin());
}

bool Copper::clear(const Shape& shape, Mask layers, const std::string& net,
                   double gap, double edge, double drill, double hole_gap) const {
    bool inside = false;
    for (const auto& ring : contours) {
        if (point_in_polygon(shape.pts.empty() ? shape.a : shape.pts.front(), ring)) inside = !inside;
        Vec2 a = ring.back();
        for (auto b : ring) {
            if (dist_segment_shape(a, b, shape) < edge + 10) return false;
            a = b;
        }
    }
    if (!inside) return false;
    for (const auto& zone : board.zones) {
        if (!zone.is_keepout) continue;
        for (const auto& layer : graph.layer_names)
            if ((mask(layer) & layers) && zone.on_layer(layer) && dist_shape_shape(shape, zone.area()) < gap + 10)
                return false;
    }
    for (const auto& node : graph.nodes) {
        if (node.net == net && (!drill || (node.type != Type::Pad && node.type != Type::Via))) continue;
        for (const auto& piece : node.copper)
            if ((layers & piece.layers) && dist_shape_shape(shape, piece.shape) < gap + 10) return false;
    }
    for (const auto& fp : board.footprints)
        for (const auto& pad : fp.pads)
            if (auto hole = pad.hole_shape_world()) {
                if (dist_shape_shape(shape, *hole) < gap + 10) return false;
                if (drill && dist_point_shape(shape.a, *hole) < drill / 2 + hole_gap + 10) return false;
            }
    for (const auto& v : board.vias)
        if (drill && norm(shape.a - v.position_um) < (v.drill_um + drill) / 2 + hole_gap + 10) return false;
    return true;
}

bool Copper::grounded(const KiCadVia& via) const {
    Mask span = 0, contact = 0;
    for (const auto& name : via.span_layers) span |= mask(name);
    const auto land = Shape::circle(via.position_um, via.size_um / 2);
    for (const auto& zone : board.zones)
        if (zone.net_name == via.net_name)
            for (const auto& fill : zone.filled_polygons)
                if (fill.is_island && (span & mask(fill.layer)) && shapes_connect(land, Shape::polygon(fill.pts_um)))
                    return false;
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& node = graph.nodes[i];
        if (!anchored[i] || node.net != via.net_name || node.type != Type::Zone || node.unfilled_zone) continue;
        for (const auto& part : node.copper)
            if (part.certain && (span & part.layers) && shapes_connect(land, part.shape) &&
                std::any_of(part.shape.pts.begin(), part.shape.pts.end(), [&](Vec2 p) {
                    return norm(p - via.position_um) > via.drill_um / 2;
                }))
                contact |= span & part.layers;
    }
    return std::popcount(contact) >= 2;
}

}  // namespace kr::rf

namespace kr {
namespace {
using namespace rf;

class Sites {
public:
    Sites(const ZoneRefillInput& input, RfViaSpec spec)
        : pcb(read_kicad_pcb(input.board)), copper(pcb), s(std::move(spec)) {
        const auto rules = input.project.empty() ? KiCadBoardRules{} : parse_kicad_project_rules(input.project).board_rules;
        require(!s.net.empty() && pcb.find_net(s.net), "Unknown plane net.");
        require(s.diameter_um > s.drill_um && s.drill_um > 0 && s.pitch_um > 0 &&
                std::isfinite(s.pitch_um) && s.clearance_um >= 0 && s.edge_um >= 0 && s.hole_gap_um >= 0 &&
                s.diameter_um >= rules.min_via_diameter_um.value_or(0) &&
                s.drill_um >= rules.min_via_drill_um.value_or(0) &&
                s.diameter_um - s.drill_um >= 2 * rules.min_via_annular_width_um.value_or(0),
                "Check the drill, ring, pitch and gaps.");
        for (auto d : {s.diameter_um, s.drill_um})
            require(d < 2147483 && std::abs(std::round(d * 1000) - d * 1000) < kZeroGap,
                    "Use the nanometre grid for via dimensions.");
        s.clearance_um = std::max({s.clearance_um, rules.min_clearance_um.value_or(0),
                                  rules.min_hole_clearance_um.value_or(0)});
        s.edge_um = std::max(s.edge_um, rules.min_copper_edge_clearance_um.value_or(0));
        s.hole_gap_um = std::max(s.hole_gap_um, rules.min_hole_to_hole_um.value_or(0));
        const auto layers = pcb.copper_layer_names();
        auto first = std::find(layers.begin(), layers.end(), s.first_layer);
        auto last = std::find(layers.begin(), layers.end(), s.last_layer);
        require(first < last && last != layers.end(), "Invalid drill span.");
        if (first != layers.begin() || last + 1 != layers.end()) {
            require(rules.allow_blind_buried_vias.value_or(false), "The project must permit blind or buried vias.");
            via.via_type = "blind";
        }
        via.start_layer = *first;
        via.end_layer = *last;
        via.span_layers.assign(first, last + 1);
        for (const auto& layer : via.span_layers) span |= copper.mask(layer);
        via.size_um = s.diameter_um;
        via.drill_um = s.drill_um;
        via.net_name = s.net;
    }

    bool add(Vec2 p) {
        via.position_um = p;
        if (!copper.clear(Shape::circle(p, s.diameter_um / 2), span, s.net, s.clearance_um,
                          s.edge_um, s.drill_um, s.hole_gap_um) || !copper.grounded(via)) return false;
        for (const auto& prior : edits.add_vias)
            if (norm(p - prior.position_um) < std::max(s.diameter_um + s.clearance_um, s.drill_um + s.hole_gap_um) + 1)
                return false;
        edits.add_vias.push_back(via);
        return true;
    }

    RfViaPreview finish(const ZoneRefillInput& input, const ZoneRefillRunner& runner) {
        if (edits.add_vias.empty()) return {input.board, {}, gaps};
        auto checked = refill(input, pcb.write_with_edits(edits), runner);
        require(checked.vias.size() == pcb.vias.size() + edits.add_vias.size(), "Via count changed.");
        std::vector<KiCadVia> added(checked.vias.begin() + static_cast<std::ptrdiff_t>(pcb.vias.size()), checked.vias.end());
        // No new via can provide its own proof of ground, even through another new via.
        checked.vias.resize(pcb.vias.size());
        const Copper after(checked);
        for (std::size_t i = 0; i < added.size(); ++i) {
            const auto& v = added[i];
            require(v.net_name == s.net && v.span_layers == via.span_layers &&
                    norm(v.position_um - edits.add_vias[i].position_um) <= kZeroGap &&
                    std::abs(v.size_um - s.diameter_um) <= kZeroGap && std::abs(v.drill_um - s.drill_um) <= kZeroGap &&
                    after.grounded(v), "A via changed or lost plane contact after refill.");
            require(after.clear(Shape::circle(v.position_um, v.size_um / 2), span, s.net, s.clearance_um,
                                s.edge_um, s.drill_um, s.hole_gap_um), "The refill blocks a via.");
        }
        return {std::move(checked.raw_text), std::move(added), gaps};
    }

    KiCadPcb pcb;
    Copper copper;
    RfViaSpec s;
    KiCadVia via;
    Mask span = 0;
    KiCadEditSet edits;
    std::vector<FenceGap> gaps;
};

struct Offset {
    Vec2 a, b;
    const KiCadArc* arc = nullptr;
    double radius = 0;
    Vec2 centre;
    bool reversed = false;

    double length() const {
        return arc ? arc->length_um() * radius / norm(arc->start_um - centre) : norm(b - a);
    }
    Vec2 at(double t) const {
        if (!arc) return a + (b - a) * t;
        const Vec2 ray = arc->point_at(reversed ? 1 - t : t) - centre;
        return centre + ray * (radius / norm(ray));
    }
};

std::vector<Offset> offset_path(const Sites& sites, const RfFence& f, double distance) {
    Vec2 p = f.origin_um;
    std::string net, layer;
    std::vector<Offset> path;
    std::set<std::string> used;
    for (const auto& id : f.track_uuids) {
        require(!id.empty() && used.insert(id).second, "Select each track once.");
        const KiCadSegment* track = nullptr;
        const KiCadArc* arc = nullptr;
        for (const auto& line : sites.pcb.segments)
            if (line.uuid == id) {
                require(!track, "Duplicate track UUID.");
                track = &line;
            }
        for (const auto& curve : sites.pcb.arcs)
            if (curve.uuid == id) {
                require(!track, "Duplicate track UUID.");
                track = arc = &curve;
            }
        require(track && !track->net_name.empty() && track->net_name != sites.s.net, "Select a signal track.");
        if (net.empty()) {
            net = track->net_name;
            layer = track->layer;
        }
        require(track->layer == layer && track->net_name == net && (sites.span & sites.copper.mask(layer)),
                "The path must follow one signal layer within the drill span.");
        const bool reverse = norm(track->end_um - p) < kZeroGap;
        const Vec2 a = reverse ? track->end_um : track->start_um;
        const Vec2 b = reverse ? track->start_um : track->end_um;
        require(norm(a - p) < kZeroGap && norm(b - a) > kZeroGap, "Disconnected or empty path.");
        Offset part;
        if (arc) {
            const Vec2 u = arc->mid_um - a, v = b - a;
            const double d = 2 * cross(u, v);
            require(d != 0, "Invalid bend.");
            part.centre = a + Vec2{dot(u, u) * v.y - dot(v, v) * u.y,
                                   dot(v, v) * u.x - dot(u, u) * v.x} * (1 / d);
            part.radius = norm(a - part.centre) - (d > 0 ? distance : -distance);
            require(part.radius > 0, "The offset consumes the bend.");
            part.arc = arc;
            part.reversed = reverse;
            part.a = part.at(0);
            part.b = part.at(1);
        } else {
            const Vec2 shift = normal(b - a) * (distance / norm(b - a));
            part.a = a + shift;
            part.b = b + shift;
        }
        path.push_back(part);
        p = b;
    }
    return path;
}

void place_side(Sites& sites, const RfFence& f, FenceSide side) {
    const auto path = offset_path(sites, f, side == FenceSide::Left ? -f.offset_um : f.offset_um);
    const double pitch = sites.s.pitch_um;
    double along = 0, previous = 0;
    std::size_t index = 0;
    bool placed = false, missed = false;
    Vec2 last = path.front().a;
    for (const auto& part : path) {
        // A sharp corner has no unique normal. Charge its entire gap to the
        // pitch test and do not put a via on the chord across the corner.
        along += norm(part.a - last);
        const double end = along + part.length();
        require(end > along && end / pitch <= 100000, "Invalid path length or pitch.");
        while (static_cast<double>(index) * pitch <= end + kZeroGap) {
            const double at = static_cast<double>(index++) * pitch;
            if (at < along - kZeroGap) continue;
            const double t = std::clamp((at - along) / part.length(), 0.0, 1.0);
            if (!sites.add(snap(part.at(t)))) {
                missed = true;
                continue;
            }
            if ((!placed && at > 0) || at - previous > pitch + kZeroGap)
                sites.gaps.push_back({side, previous, at});
            previous = at;
            placed = true;
            missed = false;
        }
        along = end;
        last = part.b;
    }
    if (!placed || missed || along - previous > pitch + kZeroGap)
        sites.gaps.push_back({side, previous, along});
}
}  // namespace

RfViaPreview stitch_grid(const ZoneRefillInput& input, const RfViaSpec& spec, const StitchGrid& grid,
                         const ZoneRefillRunner& runner) {
    Sites sites(input, spec);
    const auto& region = grid.region;
    require(region.kind == Shape::Kind::Polygon && region.pts.size() >= 3 && grid.inset_um >= 0 &&
            std::isfinite(grid.inset_um), "Check the grid polygon and inset.");
    const auto box = region.bbox();
    const double border = grid.inset_um + spec.diameter_um / 2;
    const double pitch = spec.pitch_um;
    const double rows = std::floor((box.y1 - box.y0 - 2 * border) / pitch) + 1;
    const double cols = std::floor((box.x1 - box.x0 - 2 * border) / pitch) + 1;
    if (rows <= 0 || cols <= 0) return {input.board, {}, {}};
    require(rows * cols <= 100000, "The grid exceeds 100000 sites.");
    for (int row = 0; row < rows; ++row) {
        const double shift = grid.staggered && row % 2 ? 0.5 : 0;
        for (int col = 0; col < cols; ++col) {
            const auto p = snap({box.x0 + border + (col + shift) * pitch, box.y0 + border + row * pitch});
            if (!point_in_shape(p, region) || dist_point_polyline_closed(p, region.pts) + kZeroGap < border) continue;
            if (std::any_of(region.holes.begin(), region.holes.end(), [&](const Shape& h) {
                    return dist_point_shape(p, h) + kZeroGap < border;
                })) continue;
            sites.add(p);
        }
    }
    return sites.finish(input, runner);
}

RfViaPreview fence_tracks(const ZoneRefillInput& input, const RfViaSpec& spec, const RfFence& fence,
                          const ZoneRefillRunner& runner) {
    require(!fence.track_uuids.empty() && fence.offset_um > 0 && std::isfinite(fence.offset_um),
            "Select a path and a positive offset.");
    Sites sites(input, spec);
    if (fence.side != FenceSide::Right) place_side(sites, fence, FenceSide::Left);
    if (fence.side != FenceSide::Left) place_side(sites, fence, FenceSide::Right);
    return sites.finish(input, runner);
}

}  // namespace kr
