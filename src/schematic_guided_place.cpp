// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_guided_place.hpp"

#include "kr/dru_rules.hpp"
#include "kr/placement_rules.hpp"

#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
using Result = SchematicGuidedPlace::Result;

bool on_layer(const PlacementPad& pad, const std::string& layer) {
    return pad.has_copper() && std::ranges::find(pad.copper_layers, layer) != pad.copper_layers.end();
}

bool inside(const PlacementBoard& board, const Shape& shape) {
    if (shape.kind == Shape::Kind::Polygon && shape.pts.empty()) return false;
    if (!board.inside_outline(shape.kind == Shape::Kind::Polygon ? shape.pts.front() : shape.a)) return false;
    for (const auto& ring : board.outlines)
        for (std::size_t i = 0; i < ring.size(); ++i)
            if (dist_segment_shape(ring[i], ring[(i + 1) % ring.size()], shape) <= kZeroGap) return false;
    return std::ranges::none_of(board.cutouts, [&](const Shape& cut) {
        return dist_shape_shape(shape, cut) <= kZeroGap;
    });
}

bool legal(const PlacementBoard& board, const PlacementPart& part, const KiCadDesignRules& rules) {
    // Other parts can still be outside the board. Check both ends of each pair.
    const auto matches = [&](const std::string& ref, const std::string& id) {
        return id.empty() ? ref == part.reference : id == part.uuid;
    };
    for (const auto& v : check_placement_legality(board, &rules).violations) {
        if (v.kind == PlacementViolationKind::NoBoardOutline || v.kind == PlacementViolationKind::RuleNotEvaluated ||
            matches(v.part_ref, v.part_uuid) || matches(v.other_ref, v.other_uuid)) return false;
    }
    for (const auto* cy : {&part.front_courtyard, &part.back_courtyard})
        for (const auto& shape : cy->shapes_world)
            if (!inside(board, shape)) return false;
    for (const auto& area : board.keepouts) {
        if (!area.forbid_pads) continue;
        const auto shape = Shape::polygon(area.outline_um, area.cutouts_um);
        for (const auto& pad : part.pads) {
            if (!area.layers.empty() && std::ranges::none_of(area.layers, [&](const auto& layer) {
                    return on_layer(pad, layer);
                })) continue;
            for (const auto& copper : pad.copper_shapes_world)
                if (dist_shape_shape(copper, shape) <= kZeroGap) return false;
        }
    }
    return true;
}

// Only the pads of this part can change contact. Check each contact separately.
// This also protects a track that has only one end on a pad.
Result copper_check(const KiCadPcb& pcb, const PlacementBoard& board, std::size_t index,
                    const PlacementPart& old, const KiCadDesignRules& rules, const DruEngineConfig& config) {
    const auto& part = board.parts.at(index);
    if (part.pads.size() != old.pads.size()) return Result::InvalidCopper;
    const auto engine = DruRuleEngine::compile(pcb, rules, config);
    if (!engine.ok()) return Result::InvalidCopper;
    const auto layers = pcb.copper_layer_names();
    for (std::size_t i = 0; i < part.pads.size(); ++i) {
        const auto& pad = part.pads[i];
        const auto& prior = old.pads[i];
        if (pad.pad_number != prior.pad_number || pad.uuid != prior.uuid || pad.net_name != prior.net_name ||
            pad.net_id != prior.net_id || !pad.copper_bounds_complete || !prior.copper_bounds_complete ||
            pad.has_copper() != prior.has_copper()) return Result::InvalidCopper;
        if (!pad.has_copper()) continue;
        if (pad.copper_shapes_world.empty() || layers.empty()) return Result::InvalidCopper;
        for (const auto& layer : layers) {
            if (!on_layer(pad, layer) && !on_layer(prior, layer)) continue;
            ClearanceQuery query;
            query.type_a = DruItemType::Pad;
            query.net_a = engine.net_index(pad.net_name);
            query.layer_idx = engine.layer_index(layer);
            query.pad_uuid_a = pad.uuid;
            query.footprint_ref_a = part.reference;
            query.point_um = pad.position_um;
            if (on_layer(pad, layer) && engine.query_disallow(query.type_a, query.net_a, query.layer_idx,
                    pad.position_um, {}, part.reference).disallowed) return Result::InvalidCopper;

            auto check = [&](DruItemType type, const std::string& net, const auto& distance,
                             const PlacementPart* owner = nullptr, const PlacementPad* peer = nullptr) {
                const auto gap = [&](const PlacementPad& p) {
                    double d = std::numeric_limits<double>::infinity();
                    if (on_layer(p, layer))
                        for (const auto& shape : p.copper_shapes_world) d = std::min(d, distance(shape));
                    return d;
                };
                const double after = gap(pad);
                if (!net.empty() && net == pad.net_name)
                    return after > kZeroGap && gap(prior) <= kZeroGap ? Result::Disconnected : Result::Placed;
                query.type_b = type;
                query.net_b = engine.net_index(net);
                query.pad_uuid_b = peer ? peer->uuid : "";
                query.footprint_ref_b = owner ? owner->reference : "";
                query.point_b_um = peer ? std::optional(peer->position_um) : std::nullopt;
                return after <= kZeroGap || after < engine.query_clearance(query).effective_um
                           ? Result::InvalidCopper : Result::Placed;
            };
            for (const auto& other : board.parts) {
                if (&other == &part) continue;
                for (const auto& peer : other.pads) {
                    if (!on_layer(peer, layer)) continue;
                    if (!peer.copper_bounds_complete) return Result::InvalidCopper;
                    for (const auto& shape : peer.copper_shapes_world) {
                        auto r = check(DruItemType::Pad, peer.net_name,
                            [&](const Shape& s) { return dist_shape_shape(s, shape); }, &other, &peer);
                        if (r != Result::Placed) return r;
                    }
                }
            }
            for (const auto& track : pcb.segments) {
                if (track.layer != layer) continue;
                auto r = check(DruItemType::Track, track.net_name, [&](const Shape& s) {
                    return dist_segment_shape(track.start_um, track.end_um, s) - track.width_um / 2;
                });
                if (r != Result::Placed) return r;
            }
            for (const auto& arc : pcb.arcs) {
                if (arc.layer != layer) continue;
                auto r = check(DruItemType::Track, arc.net_name, [&](const Shape& s) {
                    return arc.distance_to_shape_um(s) - arc.width_um / 2;
                });
                if (r != Result::Placed) return r;
            }
            for (const auto& via : pcb.vias) {
                if (!via.spans_layer(layer)) continue;
                auto r = check(DruItemType::Via, via.net_name, [&](const Shape& s) {
                    return dist_point_shape(via.position_um, s) - via.size_um / 2;
                });
                if (r != Result::Placed) return r;
            }
            for (const auto& zone : pcb.zones)
                for (const auto& fill : zone.filled_polygons) {
                    if (fill.layer != layer) continue;
                    const auto shape = Shape::polygon(fill.pts_um);
                    auto r = check(DruItemType::Zone, zone.net_name,
                                   [&](const Shape& s) { return dist_shape_shape(s, shape); });
                    if (r != Result::Placed) return r;
                }
        }
    }
    return Result::Placed;
}
}  // namespace

SchematicGuidedPlace::SchematicGuidedPlace(GuiDocument& document, GuiCrossProbe& probe,
                                           std::span<const Pin> selection)
    : document_(document), probe_(probe), revision_(document.revision()), source_(document.snapshot().design) {
    const auto& pcb = probe.pcb().board();
    if (source_->board != pcb.raw_text)
        throw std::invalid_argument("Load the same board in the document and the schematic view.");
    board_ = extract_placement_board(pcb);
    const auto locked = board_.locked_group_members();
    std::set<std::size_t> seen;
    for (const auto& pin : selection) {
        probe.from_pin(pin, false, true);
        if (!probe.focus()) {
            issues_.push_back({pin, probe.status() == GuiCrossProbe::Status::Ambiguous
                                        ? Problem::Ambiguous : Problem::Absent});
            continue;
        }
        const auto index = probe.focus()->pad.first;
        if (!seen.insert(index).second) continue;
        const auto& part = board_.parts.at(index);
        if (part.locked || locked.contains(part.uuid)) issues_.push_back({pin, Problem::Locked});
        else queue_.push_back({pin, index});
    }
    // Give the placement writer one footprint. Keep the layer and net tables for pad geometry.
    header_ = "(kicad_pcb ";
    for (const auto& node : pcb.root.items)
        if (node.head() == "version" || node.head() == "layers" || node.head() == "net")
            header_.append(pcb.raw_text, node.byte_start, node.byte_end - node.byte_start);
    highlight();
}

bool SchematicGuidedPlace::stale() const {
    return revision_ != document_.revision() || probe_.pcb().board().raw_text != source_->board;
}

void SchematicGuidedPlace::highlight() {
    if (remaining().empty()) probe_.clear();
    else probe_.from_pin(queue_[next_].symbol, false, true);
}

PlacementWriteResult SchematicGuidedPlace::move(Pose cursor) const {
    const auto& pcb = probe_.pcb().board();
    const auto& fp = pcb.footprints.at(queue_[next_].footprint);
    auto text = header_ + pcb.raw_text.substr(fp.byte_start, fp.byte_end - fp.byte_start) + ")";
    return apply_placement_moves_to_pcb_text(text, {{fp.reference, fp.uuid, cursor.x_um, cursor.y_um,
                                                    cursor.angle_deg, cursor.side, 0}});
}

std::optional<SchematicGuidedPlace::Preview> SchematicGuidedPlace::preview(Pose cursor) const {
    if (remaining().empty() || stale()) return std::nullopt;
    const auto moved = move(cursor);
    if (!moved.ok) return std::nullopt;
    Preview out{queue_[next_], extract_placement_board_from_text(moved.pcb_text).parts.at(0), {}};
    for (const auto& pad : out.part.pads) {
        if (pad.net_name.empty() || !pad.has_copper()) continue;
        for (std::size_t i = 0; i < board_.parts.size(); ++i) {
            if (i == out.active.footprint) continue;
            for (const auto& peer : board_.parts[i].pads)
                if (peer.has_copper() && peer.net_name == pad.net_name)
                    out.lines.push_back({pad.net_name, pad.position_um, peer.position_um});
        }
    }
    return out;
}

SchematicGuidedPlace::Result SchematicGuidedPlace::drop(Pose cursor) {
    error_.clear();
    if (remaining().empty()) return Result::Empty;
    if (stale()) return Result::Stale;
    if (document_.preview()) return Result::Busy;
    const auto moved = move(cursor);
    if (!moved.ok) {
        error_ = moved.errors.at(0);
        return Result::Illegal;
    }
    if (!moved.applied_moves) return Result::Unchanged;
    const auto index = queue_[next_].footprint;
    const auto& old = board_.parts.at(index);
    GuiCommand command;
    command.base_revision = revision_;
    command.edits.replace_top_level_raw.emplace_back(old.top_level_index,
        moved.pcb_text.substr(header_.size(), moved.pcb_text.size() - header_.size() - 1));
    try {
        document_.stage(command);
        const auto& design = *document_.preview();
        const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
        auto candidate = extract_placement_board(pcb);
        KiCadDesignRules rules;
        if (design.project) rules = parse_kicad_project_rules(*design.project);
        DruEngineConfig config;
        if (design.rules) {
            config.raw_dru_text = *design.rules;
            rules.placement_rules = parse_placement_rules(*design.rules);
        }
        const auto result = legal(candidate, candidate.parts.at(index), rules)
            ? copper_check(pcb, candidate, index, old, rules, config) : Result::Illegal;
        if (result != Result::Placed) {
            document_.cancel();
            return result;
        }
        document_.accept();
        board_ = std::move(candidate);
    } catch (const std::runtime_error& e) {
        document_.cancel();
        error_ = e.what();
        return Result::Error;
    } catch (...) {
        document_.cancel();
        throw;
    }
    revision_ = document_.revision();
    ++next_;
    highlight();
    return Result::Placed;
}

bool SchematicGuidedPlace::undo() {
    if (!next_ || stale() || document_.preview()) return false;
    document_.undo();
    board_ = extract_placement_board_from_text(document_.snapshot().design->board);
    revision_ = document_.revision();
    --next_;
    highlight();
    return true;
}

void SchematicGuidedPlace::cancel() {
    queue_.clear();
    next_ = 0;
    highlight();
}

}  // namespace kr
