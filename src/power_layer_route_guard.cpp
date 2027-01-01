// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/power_layer_route_guard.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

namespace kr {
namespace {
using Mask = std::uint64_t;
constexpr Mask bit(std::size_t layer) { return Mask{1} << layer; }

// The first and last copper layers can carry tracks on a two-sided board.
Mask protected_layers(Mask power, std::size_t count, bool protect_outer) {
    if (protect_outer || !power) return power;
    return power & ~(bit(0) | bit(count - 1));
}

Mask power_layers(const KiCadPcb& pcb, const std::vector<std::string>& names) {
    if (names.empty() || names.size() > 64 || pcb.copper_layer_names() != names)
        throw std::invalid_argument("Invalid or mismatched copper stack");
    Mask power = 0;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto* layer = pcb.find_layer(names[i]);
        if (!seen.insert(names[i]).second || layer->kind == KiCadLayerKind::User)
            throw std::invalid_argument("Duplicate or unsupported copper layer");
        if (layer->kind == KiCadLayerKind::Power) power |= bit(i);
    }
    return power;
}
}  // namespace

PowerLayerRouteGuard::PowerLayerRouteGuard(const Board& board, const KiCadPcb& pcb,
                                           const PowerLayerPermissions& permissions)
    : board_(board), layers_(pcb.copper_layer_names()) {
    if (layers_.size() != board.layers.size()) throw std::invalid_argument("Wrong copper layer count");
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        const auto& name = board.layers[i].name;
        if (name != layers_[i] && name != pcb.find_layer(layers_[i])->user_name)
            throw std::invalid_argument("Wrong copper layer order");
    }
    power_ = power_layers(pcb, layers_);
    protected_power_ = protected_layers(power_, layers_.size(), permissions.protect_outer_power_layers);
    const Mask all = ~Mask{0} >> (64 - layers_.size());
    for (const auto& net : board.nets) {
        if (!indices_.emplace(net.name, masks_.size()).second) throw std::invalid_argument("Duplicate net");
        masks_.push_back(all & ~protected_power_);
    }
    for (const auto& net : permissions.power_and_ground) masks_[indices_.at(net)] = all;
    for (const auto* grants : {&permissions.per_net, &permissions.plan}) {
        for (const auto& [net, names] : *grants) {
            auto& mask = masks_[indices_.at(net)];
            for (const auto& name : names) {
                const auto it = std::find(layers_.begin(), layers_.end(), name);
                if (it == layers_.end() || !(power_ & bit(it - layers_.begin())))
                    throw std::invalid_argument("Grant must identify a power layer");
                mask |= bit(it - layers_.begin());
            }
        }
    }
}

std::vector<Mask> PowerLayerRouteGuard::automatic_masks(const Board& board, const RouterOptions& options) {
    if (std::none_of(board.layers.begin(), board.layers.end(), [](const Layer& l) { return l.power; })) return {};
    if (board.layers.size() > 64) throw std::invalid_argument("Power layer protection supports up to 64 copper layers");
    Mask power = 0;
    for (std::size_t l = 0; l < board.layers.size(); ++l)
        if (board.layers[l].power) power |= bit(l);
    power = protected_layers(power, board.layers.size(), options.protect_outer_power_layers);
    if (!power) return {};
    std::vector<Mask> masks(board.nets.size(), ~power);
    // Only an input pour or an exact assignment identifies the owner. Never infer it from the net name.
    for (const auto& p : board.planes)
        if (!p.generated && p.net >= 0 && static_cast<std::size_t>(p.net) < masks.size() &&
            p.layer >= 0 && static_cast<std::size_t>(p.layer) < board.layers.size())
            masks[p.net] |= bit(p.layer);
    for (const auto* specs : {&options.plane_specs, &options.power_layer_allowlist}) {
        for (const auto& spec : *specs) {
            PlaneSpec grant;
            std::string error;
            if (!parse_plane_spec(spec, grant, error)) continue;
            const int n = board.net_index(grant.net_name), l = board.layer_index(grant.layer_name);
            if (n >= 0 && l >= 0) masks[n] |= bit(l);
        }
    }
    return masks;
}

void PowerLayerRouteGuard::check_output(const Board& board, const RouterOptions& options, const RouteResult& result) {
    // Include post-processing and runs with the optional clearance check off. Reject the whole result.
    const auto masks = automatic_masks(board, options);
    if (masks.empty()) return;
    for (std::size_t n = 0; n < result.nets.size(); ++n) {
        const auto check = [&](int layer) {
            if (layer < 0 || static_cast<std::size_t>(layer) >= board.layers.size() || !(masks.at(n) & bit(layer)))
                throw std::logic_error("Automatic track on a forbidden layer for net " + board.nets.at(n).name);
        };
        for (const auto& wire : result.nets[n].wires) check(wire.layer);
        for (const auto& arc : result.nets[n].arcs) check(arc.layer);
    }
}

void PowerLayerRouteGuard::restrict_layers(std::span<Mask> masks) const {
    if (masks.size() != masks_.size()) throw std::invalid_argument("Wrong layer mask count");
    for (std::size_t i = 0; i < masks.size(); ++i) masks[i] &= masks_[i];
}

RouterOptions PowerLayerRouteGuard::filtered(RouterOptions options) const {
    if (protected_power_ & (bit(0) | bit(layers_.size() - 1))) options.protect_outer_power_layers = true;
    std::vector<std::string> names;
    for (const auto& layer : board_.layers) names.push_back(layer.name);
    // The legacy matcher folds case. Two exact names that fold to one
    // pattern cannot safely express different grants through this adapter.
    std::map<std::string, Mask> folded;
    for (std::size_t net = 0; net < masks_.size(); ++net) {
        auto key = board_.nets[net].name;
        for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (folded.emplace(key, masks_[net]).first->second != masks_[net])
            throw std::invalid_argument("Case-sensitive grants require direct mask intersection");
        for (std::size_t i = 0; i < layers_.size(); ++i)
            if (protected_power_ & masks_[net] & bit(i))
                options.power_layer_allowlist.push_back(board_.nets[net].name + ":" + names[i]);
        if ((masks_[net] & protected_power_) == protected_power_) continue;
        NetLayerRestriction rule;
        rule.pattern = board_.nets[net].name;
        if (rule.pattern.find_first_of("*?") != std::string::npos)
            throw std::invalid_argument("Literal wildcard in net name requires direct mask intersection");
        for (std::size_t i = 0; i < layers_.size(); ++i) {
            if (!(masks_[net] & bit(i))) continue;
            if (dru_layer_mask(names[i], names) != bit(i) || (dru_layer_mask(names[i], layers_) & ~bit(i)))
                throw std::invalid_argument("Ambiguous layer alias requires direct mask intersection");
            rule.allowed_layers.push_back(names[i]);
        }
        options.net_layer_restrictions.push_back(std::move(rule));
    }
    return options;
}

std::vector<PowerLayerFinding> PowerLayerRouteGuard::audit(AutomaticStage stage, const RouteResult& result,
                                                           const KiCadPcb& refilled) const {
    using Kind = PowerLayerFinding::Kind;
    if (result.nets.size() != masks_.size() || power_layers(refilled, layers_) != power_)
        throw std::invalid_argument("Routing result or stack does not match guard");
    std::vector<PowerLayerFinding> findings;
    for (std::size_t n = 0; n < result.nets.size(); ++n) {
        const auto& route = result.nets[n];
        const auto check = [&](const auto& tracks, Kind kind) {
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                const int layer = tracks[i].layer;
                if (layer < 0 || static_cast<std::size_t>(layer) >= layers_.size() || !(allowed(n) & bit(layer)))
                    findings.push_back({stage, kind, n, i, layer});
            }
        };
        check(route.wires, Kind::Wire);
        check(route.arcs, Kind::Arc);
        const auto& net = board_.nets[n];
        for (std::size_t i = 0; i < route.vias.size(); ++i) {
            const auto& via = route.vias[i];
            const auto& pad = board_.vias.at(via.padstack);
            const auto span = resolve_via_span(board_, pad);
            const Vec2 center{via.pos.x, -via.pos.y};  // routing frame to KiCad
            if (!span.valid(static_cast<int>(layers_.size())) || !std::isfinite(center.x) ||
                !std::isfinite(center.y) || !valid_length_um(pad.diameter) || pad.diameter == 0)
                throw std::invalid_argument("Invalid routed via");
            for (int l = span.from; l <= span.to; ++l) {
                if (!(power_ & bit(l))) continue;
                for (const auto& zone : refilled.zones) {
                    if (zone.is_keepout || (!net.name.empty() && zone.net_name == net.name) ||
                        !zone.on_layer(layers_[l])) continue;
                    const int other = board_.net_index(zone.net_name);
                    const double foreign = other < 0 ? 0 : board_.nets[other].clearance;
                    const double radius = pad.diameter / 2 +
                        std::max({net.clearance, foreign, board_.default_clearance, zone.clearance_um});
                    bool filled = false;
                    for (const auto& polygon : zone.filled_polygons) {
                        if (polygon.layer != layers_[l] || polygon.pts_um.size() < 3) continue;
                        filled = true;
                        if (point_in_polygon(center, polygon.pts_um) ||
                            dist_point_polyline_closed(center, polygon.pts_um) < radius) {
                            findings.push_back({stage, Kind::Antipad, n, i, l});
                            break;
                        }
                    }
                    if (!filled && dist_point_shape(center, zone.area()) < radius)
                        findings.push_back({stage, Kind::MissingFill, n, i, l});
                }
            }
        }
    }
    return findings;
}

std::vector<PowerLayerFinding> PowerLayerRouteGuard::audit_export(AutomaticStage stage, const KiCadPcb& output) const {
    if (power_layers(output, layers_) != power_) throw std::invalid_argument("Changed power layer declaration");
    std::vector<PowerLayerFinding> findings;
    const auto check = [&](const auto& tracks, PowerLayerFinding::Kind kind) {
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const auto& track = tracks[i];
            const auto layer = std::find(layers_.begin(), layers_.end(), track.layer);
            if (layer == layers_.end()) throw std::invalid_argument("Unknown exported track layer");
            const int l = static_cast<int>(layer - layers_.begin());
            if (!(protected_power_ & bit(l))) continue;
            const auto it = indices_.find(track.net_name);
            const auto net = it == indices_.end() ? std::string::npos : it->second;
            if (net == std::string::npos || !(allowed(net) & bit(l)))
                findings.push_back({stage, kind, net, i, l});
        }
    };
    check(output.segments, PowerLayerFinding::Kind::Wire);
    check(output.arcs, PowerLayerFinding::Kind::Arc);
    return findings;
}

}  // namespace kr
