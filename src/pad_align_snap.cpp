// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pad_align_snap.hpp"

#include "kr/dru_rules.hpp"
#include "kr/placement_rules.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
using Axis = PadAlignSnap::Axis;
using Edge = PadAlignSnap::Edge;
using Gap = PadAlignSnap::Gap;
using Preview = PadAlignSnap::Preview;

const std::string& id(const PlacementPart& part) {
    return part.uuid.empty() ? part.reference : part.uuid;
}

std::string id(const PlacementPart& part, const PlacementPad& pad) {
    if (!pad.uuid.empty()) return pad.uuid;
    // Some files have no pad UUID. A part can have several pads with the same number.
    return id(part) + "/" + pad.pad_number + "@" + std::to_string(std::llround(pad.local_position_um.x * 1000)) +
           "," + std::to_string(std::llround(pad.local_position_um.y * 1000));
}

struct Candidate {
    std::string active, peer;
    Axis axis;
    double delta;
    std::size_t pad;
    Vec2 target;

    auto key() const { return std::tuple(std::abs(delta), std::string_view(active), std::string_view(peer), axis); }
};

std::optional<Candidate> select(const PlacementBoard& board, const PlacementPart& part,
                                PadAlignSnap::Pose cursor, double tolerance) {
    std::optional<Candidate> best;
    for (std::size_t i = 0; i < part.pads.size(); ++i) {
        const auto& pad = part.pads[i];
        // KiCad stores the local coordinates for the current side. Flip Y only on a side change.
        auto local = pad.local_position_um;
        if (part.side != cursor.side) local.y = -local.y;
        const auto center = Vec2{cursor.x_um, cursor.y_um} + rotate(local, -cursor.angle_deg);
        for (const auto& other : board.parts) {
            if (&other == &part) continue;
            for (const auto& peer : other.pads) {
                for (auto axis : {Axis::X, Axis::Y}) {
                    const auto d = peer.position_um - center;
                    const double delta = axis == Axis::X ? d.x : d.y;
                    if (std::abs(delta) > tolerance) continue;
                    Candidate c{id(part, pad), id(other, peer), axis, delta, i, peer.position_um};
                    if (!best || c.key() < best->key()) best = std::move(c);
                }
            }
        }
    }
    return best;
}

double distance(const Shape& shape, const Edge& edge) {
    if (const auto* arc = std::get_if<KiCadArc>(&edge))
        return std::max(0.0, arc->distance_to_shape_um(shape) - arc->width_um / 2);
    return dist_shape_shape(shape, std::get<Shape>(edge));
}

// Keep the two boundary elements for the display. Use the solid shapes for the gap.
template<class Visit>
void edges(const Shape& shape, const Visit& visit) {
    if (shape.kind == Shape::Kind::Polygon) {
        for (std::size_t i = 0; i < shape.pts.size(); ++i)
            visit(Shape::capsule(shape.pts[i], shape.pts[(i + 1) % shape.pts.size()], 0));
    } else {
        visit(shape);
    }
    for (const auto& hole : shape.holes) edges(hole, visit);
}

void measure(std::optional<Gap>& nearest, const std::string& a, const std::string& b,
             const std::string& layer, const Shape& active, const Edge& peer,
             double gap, double limit, bool pass) {
    if (nearest && std::tie(nearest->actual_um, nearest->active_id, nearest->peer_id, nearest->layer)
                       <= std::tie(gap, a, b, layer)) return;
    double best = std::numeric_limits<double>::infinity();
    bool facing = false;
    edges(active, [&](const Shape& first) {
        const auto test = [&](const Edge& second) {
            const double d = distance(first, second);
            // At a corner, prefer the two parallel faces that set the same gap.
            const auto* line = std::get_if<Shape>(&second);
            bool faces = false;
            if (first.kind == Shape::Kind::Capsule && line && line->kind == Shape::Kind::Capsule) {
                const auto axis = first.b - first.a;
                const double a0 = dot(line->a - first.a, axis);
                const double a1 = dot(line->b - first.a, axis);
                faces = cross(axis, line->b - line->a) == 0 &&
                        std::min(a0, a1) < dot(axis, axis) && std::max(a0, a1) > 0;
            }
            if (d < best || (d == best && faces && !facing)) {
                facing = faces;
                best = d;
                nearest = Gap{a, b, layer, first, second, gap, limit, pass};
            }
        };
        if (const auto* shape = std::get_if<Shape>(&peer)) edges(*shape, test);
        else test(peer);
    });
}

bool matches(const PlacementPart& p, const std::string& ref, const std::string& uuid) {
    return uuid.empty() ? p.reference == ref : p.uuid == uuid;
}

bool inside(const PlacementBoard& board, const Shape& shape) {
    if (!board.inside_outline(shape.kind == Shape::Kind::Polygon ? shape.pts.at(0) : shape.a)) return false;
    for (const auto& ring : board.outlines)
        for (std::size_t i = 0; i < ring.size(); ++i)
            if (dist_segment_shape(ring[i], ring[(i + 1) % ring.size()], shape) <= kZeroGap) return false;
    return std::ranges::none_of(board.cutouts, [&](const Shape& cut) {
        return dist_shape_shape(shape, cut) <= kZeroGap;
    });
}

void placement(Preview& out, const PlacementBoard& board, std::size_t index, const KiCadDesignRules& rules) {
    const auto& part = board.parts[index];
    const auto report = check_placement_legality(board, &rules);
    for (const auto& v : report.violations) {
        if (v.severity == "warning") continue;
        if (v.kind == PlacementViolationKind::NoBoardOutline || v.kind == PlacementViolationKind::RuleNotEvaluated ||
            matches(part, v.part_ref, v.part_uuid) || matches(part, v.other_ref, v.other_uuid))
            out.placement_ok = false;
    }
    const PlacementRuleChecker checker(board, rules);
    for (bool back : {false, true}) {
        const auto& cy = back ? part.back_courtyard : part.front_courtyard;
        for (const auto& shape : cy.shapes_world)
            if (!inside(board, shape)) out.placement_ok = false;
        for (std::size_t j = 0; j < board.parts.size(); ++j) {
            if (j == index || cy.empty()) continue;
            const auto& other = board.parts[j];
            const auto& peer = back ? other.back_courtyard : other.front_courtyard;
            if (peer.empty()) continue;
            // A zero gap gives the effective positive limits, with the KiCad tolerances.
            // Use the actual report for overlap, severity and conditions.
            double limit = 0;
            const auto [lo, hi] = std::minmax(index, j);
            for (const auto& hit : checker.pair(lo, hi, back, 0, false))
                if (hit.rule < 0 || rules.placement_rules.at(hit.rule).severity != "warning")
                    limit = std::max(limit, hit.limit_um);
            const bool pass = std::ranges::none_of(report.violations, [&](const auto& v) {
                return v.severity != "warning" && v.side == (back ? "back" : "front") &&
                       matches(board.parts[lo], v.part_ref, v.part_uuid) &&
                       matches(board.parts[hi], v.other_ref, v.other_uuid);
            });
            for (const auto& a : cy.shapes_world)
                for (const auto& b : peer.shapes_world)
                    measure(out.courtyard, id(part), id(other), cy.layer, a, b,
                            dist_shape_shape(a, b), limit, pass);
        }
    }
}

bool on(const PlacementPad& pad, const std::string& layer) {
    return pad.has_copper() && std::ranges::find(pad.copper_layers, layer) != pad.copper_layers.end();
}

void copper(Preview& out, const KiCadPcb& pcb, const PlacementBoard& board, std::size_t index,
            const PlacementPart& old, const KiCadDesignRules& rules, const std::string& text) {
    DruEngineConfig config;
    config.raw_dru_text = text;
    const auto engine = DruRuleEngine::compile(pcb, rules, config);
    const auto& part = board.parts[index];
    const auto layers = pcb.copper_layer_names();
    if (!engine.ok() || layers.empty()) {
        out.copper_ok = false;
        return;
    }
    for (std::size_t i = 0; i < part.pads.size(); ++i) {
        const auto& pad = part.pads[i];
        const auto& prior = old.pads[i];
        if (!pad.has_copper()) continue;
        if (!prior.copper_bounds_complete || !pad.copper_bounds_complete || pad.copper_shapes_world.empty())
            out.copper_ok = false;
        for (const auto& s : pad.copper_shapes_world)
            if (!inside(board, s)) out.copper_ok = false;
        for (const auto& layer : layers) {
            if (!on(pad, layer) && !on(prior, layer)) continue;
            ClearanceQuery q;
            q.type_a = DruItemType::Pad;
            q.net_a = engine.net_index(pad.net_name);
            q.layer_idx = engine.layer_index(layer);
            q.pad_uuid_a = pad.uuid;
            q.footprint_ref_a = part.reference;
            q.point_um = pad.position_um;
            if (on(pad, layer)) {
                if (engine.query_disallow(q.type_a, q.net_a, q.layer_idx, pad.position_um, {}, part.reference)
                        .disallowed) out.copper_ok = false;
                for (const auto& area : board.keepouts) {
                    if (!area.forbid_pads || (!area.layers.empty() &&
                        std::ranges::find(area.layers, layer) == area.layers.end())) continue;
                    const auto shape = Shape::polygon(area.outline_um, area.cutouts_um);
                    for (const auto& s : pad.copper_shapes_world)
                        if (dist_shape_shape(s, shape) <= kZeroGap) out.copper_ok = false;
                }
            }
            const auto check = [&](ClearanceQuery query, const std::string& net, const std::string& name,
                                   const Edge& edge) {
                // Keep all existing contacts. A connection on another layer cannot replace one.
                if (!net.empty() && net == pad.net_name) {
                    const auto touches = [&](const PlacementPad& p) {
                        return on(p, layer) && std::ranges::any_of(p.copper_shapes_world, [&](const Shape& s) {
                            return distance(s, edge) <= kZeroGap;
                        });
                    };
                    if (touches(prior) && !touches(pad)) out.copper_ok = false;
                    return;
                }
                if (!on(pad, layer)) return;
                query.net_b = engine.net_index(net);
                const auto rule = engine.query_clearance(query);
                for (const auto& shape : pad.copper_shapes_world) {
                    const double d = distance(shape, edge);
                    const bool pass = !rule.conflict && d > kZeroGap && d >= rule.effective_um;
                    if (!pass) out.copper_ok = false;
                    measure(out.copper, id(old, prior), name, layer, shape, edge, d, rule.effective_um, pass);
                }
            };
            for (const auto& other : board.parts) {
                if (&other == &part) continue;
                for (const auto& peer : other.pads) {
                    if (!on(peer, layer)) continue;
                    if (!peer.copper_bounds_complete || peer.copper_shapes_world.empty()) out.copper_ok = false;
                    auto pair = q;
                    pair.type_b = DruItemType::Pad;
                    pair.pad_uuid_b = peer.uuid;
                    pair.footprint_ref_b = other.reference;
                    pair.point_b_um = peer.position_um;
                    for (const auto& shape : peer.copper_shapes_world)
                        check(pair, peer.net_name, id(other, peer), shape);
                }
            }
            for (const auto& track : pcb.segments) {
                if (track.layer != layer) continue;
                auto line = q;
                line.type_b = DruItemType::Track;
                line.segment_b_um = {track.start_um, track.end_um};
                check(line, track.net_name, track.uuid,
                      Shape::capsule(track.start_um, track.end_um, track.width_um / 2));
            }
            for (const auto& arc : pcb.arcs) {
                if (arc.layer != layer) continue;
                auto curve = q;
                curve.type_b = DruItemType::Track;
                curve.point_b_um = arc.mid_um;
                check(curve, arc.net_name, arc.uuid, arc);
            }
            for (const auto& via : pcb.vias) {
                if (!via.spans_layer(layer)) continue;
                auto hole = q;
                hole.type_b = DruItemType::Via;
                hole.point_b_um = via.position_um;
                check(hole, via.net_name, via.uuid, Shape::circle(via.position_um, via.size_um / 2));
            }
            for (const auto& zone : pcb.zones)
                for (const auto& fill : zone.filled_polygons) {
                    if (fill.layer != layer) continue;
                    auto pour = q;
                    pour.type_b = DruItemType::Zone;
                    check(pour, zone.net_name, zone.uuid, Shape::polygon(fill.pts_um));
                }
        }
    }
}
}  // namespace

PadAlignSnap::PadAlignSnap(const GuiDesign& design, std::size_t footprint, Action action, double tolerance_um)
    : index_(footprint), action_(action), tolerance_(tolerance_um), source_(design.board),
      rules_text_(design.rules.value_or("")) {
    if (!std::isfinite(tolerance_) || tolerance_ < 0) throw std::invalid_argument("Invalid snap tolerance.");
    const auto pcb = read_kicad_pcb(source_, UnknownBoardToken::Preserve);
    board_ = extract_placement_board(pcb);
    const auto& fp = pcb.footprints.at(index_);
    footprint_ = source_.substr(fp.byte_start, fp.byte_end - fp.byte_start);
    header_ = "(kicad_pcb ";
    for (const auto& node : pcb.root.items)
        if (node.head() == "version" || node.head() == "layers" || node.head() == "net")
            header_.append(source_, node.byte_start, node.byte_end - node.byte_start);
    if (design.project) rules_ = parse_kicad_project_rules(*design.project);
    if (design.rules) rules_.placement_rules = parse_placement_rules(rules_text_);
}

std::optional<PadAlignSnap::Preview> PadAlignSnap::preview(Pose cursor) const {
    const auto& old = board_.parts[index_];
    if (!std::isfinite(cursor.x_um) || !std::isfinite(cursor.y_um) || !std::isfinite(cursor.angle_deg) ||
        old.locked || board_.locked_group_members().contains(old.uuid)) return std::nullopt;
    const auto snap = select(board_, old, cursor, tolerance_);
    if (snap) {
        // Do not show a guide if either ID can identify a different pad.
        std::size_t active = 0, peer = 0;
        for (const auto& owner : board_.parts)
            for (const auto& pad : owner.pads) {
                const auto key = id(owner, pad);
                if (key == snap->active) ++active;
                if (key == snap->peer) ++peer;
            }
        if (active != 1 || peer != 1) return std::nullopt;
        (snap->axis == Axis::X ? cursor.x_um : cursor.y_um) += snap->delta;
    }
    const auto written = apply_placement_moves_to_pcb_text(header_ + footprint_ + ")",
        {{old.reference, old.uuid, cursor.x_um, cursor.y_um, cursor.angle_deg, cursor.side, 0}});
    if (!written.ok) return std::nullopt;

    // Check the exact bytes that the caller can save. This includes the file coordinate precision.
    auto text = source_;
    text.replace(old.byte_start, footprint_.size(), written.pcb_text, header_.size(),
                 written.pcb_text.size() - header_.size() - 1);
    const auto pcb = read_kicad_pcb(text, UnknownBoardToken::Preserve);
    auto board = extract_placement_board(pcb);
    auto& part = board.parts.at(index_);
    if (part.pads.size() != old.pads.size()) return std::nullopt;
    Preview out;
    if (action_ == Action::Move) out.original = Pose{old.x_um, old.y_um, old.angle_deg, old.side};
    for (std::size_t i = 0; i < part.pads.size(); ++i) {
        const auto& pad = part.pads[i];
        const auto& prior = old.pads[i];
        if (pad.uuid != prior.uuid || pad.pad_number != prior.pad_number || pad.net_name != prior.net_name ||
            pad.net_id != prior.net_id || pad.has_copper() != prior.has_copper()) return std::nullopt;
        if (pad.net_name.empty() || !pad.has_copper()) continue;
        for (const auto& other : board.parts) {
            if (&other == &part) continue;
            for (const auto& peer : other.pads)
                if (peer.has_copper() && peer.net_name == pad.net_name)
                    out.lines.push_back({pad.net_name, pad.position_um, peer.position_um});
        }
    }
    if (snap) {
        const auto center = part.pads[snap->pad].position_um;
        const auto value = [&](Vec2 p) { return snap->axis == Axis::X ? p.x : p.y; };
        // The writer rounds the footprint origin to the nearest nanometer.
        if (std::abs(value(center) - value(snap->target)) > 0.0005 + kZeroGap) return std::nullopt;
        out.guide = Guide{snap->active, snap->peer, center, snap->target, snap->axis, value(snap->target)};
    }
    placement(out, board, index_, rules_);
    copper(out, pcb, board, index_, old, rules_, rules_text_);
    out.part = std::move(part);
    if (out.placement_ok && out.copper_ok) out.accepted_board = std::move(text);
    return out;
}

}  // namespace kr
