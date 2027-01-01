// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/stackup_profile_binder.hpp"

#include "kr/bus_router.hpp"
#include "kr/constraint_workbook.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/native_board_model.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr {

struct TraceProfileBinding {
    std::weak_ptr<const int> revision;
    RoutingProfile profile;
    KiCadDesignRules rules;
    SignalTraceProfiles expected;  // Captured before the binding is attached.
    bool native_stack;
};

namespace detail {

std::string profile_error(const KiCadPcb& board, const SignalTraceProfiles& profiles,
                          const KiCadDesignRules* rules) {
    SignalTraceProfiles bound;
    for (const auto& entry : profiles)
        if (entry.second.binding) bound.insert(entry);
    try {
        if (!bound.empty()) measure_profile_copper(board, bound, rules);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}

double round_profile_dimension(double value, double grid_um, double lo, double hi) {
    // Use integral nanometres for the process pitch. Compare the final
    // board dimension with the bracket, including its fixed endpoints.
    const double pitch = std::round(grid_um * 1000);
    if (!valid_length_um(grid_um) || pitch < 1 || std::abs(pitch - grid_um * 1000) > 1e-6)
        throw std::invalid_argument("process pitch must be a whole number of nanometres");
    const double rounded = std::round(value * 1000 / pitch) * pitch / 1000;
    if (!valid_length_um(rounded) || rounded <= 0 || rounded < lo || rounded > hi)
        throw std::invalid_argument("off process or board grid");
    return rounded;
}

void check_profile_stack(const KiCadPcb& board, const RoutingProfile& profile) {
    const auto& native = board.stackup;
    auto stack = profile.stack.sample_stackup(board, profile.region, profile.frequency_hz);
    if (!native.has_stackup) return;  // The profile supplies the complete external stack.
    // Item 650 stores Dk and Df at the material reference frequency. Its
    // manifest must agree with both the selected model and the actual plies.
    if (const auto* title = board.root.find("title_block")) {
        for (const auto* comment : title->find_all("comment")) {
            const auto value = comment->atom_at(2);
            if (!value.starts_with("kr.stackup.")) continue;
            if (StackupModel::from_kicad_pcb(board.serialize()).to_json() != profile.stack.to_json())
                throw std::invalid_argument("stale stackup manifest");
            stack = read_kicad_pcb(profile.stack.to_kicad_pcb(profile.region)).stackup;
            break;
        }
    }
    auto foil = [](const auto& a, const auto& b) {
        return a.canonical_name == b.canonical_name && a.thickness_um == b.thickness_um;
    };
    auto ply = [](const auto& a, const auto& b) {
        return a.material == b.material && a.thickness_um == b.thickness_um &&
               a.epsilon_r == b.epsilon_r && a.loss_tangent == b.loss_tangent;
    };
    if (!std::ranges::equal(stack.copper_layers, native.copper_layers, foil) ||
        !std::ranges::equal(stack.dielectrics, native.dielectrics, [&](const auto& a, const auto& b) {
            return ply(a, b) && a.upper_copper_layer == b.upper_copper_layer &&
                   a.lower_copper_layer == b.lower_copper_layer;
        }) || !std::ranges::equal(stack.solder_masks, native.solder_masks, [&](const auto& a, const auto& b) {
            return ply(a, b) && a.name == b.name;
        }))
        throw std::invalid_argument("profile and board stack differ");
}

void bind_reference_layers(DiffPairIntent& intent, const RoutingProfile& profile) {
    const auto& foils = profile.stack.regions.at(profile.region).foils;
    std::vector<std::string> references;
    for (std::size_t i = 0; i < foils.size(); ++i) {
        if (foils[i].layer != profile.layer) continue;
        if (i > 0) references.push_back(foils[i - 1].layer);
        if (i + 1 < foils.size()) references.push_back(foils[i + 1].layer);
    }
    if (!intent.reference_layers.empty() && !std::ranges::is_permutation(intent.reference_layers, references))
        throw std::invalid_argument("pair references conflict with profile");
    intent.reference_layers = std::move(references);
    intent.reference_source = ReferenceLayerSource::Explicit;
}

void check_pair_clearance(const DruRuleEngine& engine, const DiffPairIntent& pair,
                          const std::string& layer, double gap_um) {
    ClearanceQuery q;
    q.net_a = engine.net_index(pair.net_p);
    q.net_b = engine.net_index(pair.net_n);
    q.layer_idx = engine.layer_index(layer);
    const auto clearance = engine.query_clearance(q);
    if (clearance.conflict || clearance.effective_um > gap_um ||
        engine.pair_clearance_upper_bound_um(q.net_a, q.net_b) > gap_um)
        throw std::invalid_argument("pair clearance exceeds profile gap for " + pair.name);
}

void protect_profile_rates(SignalTraceProfiles& profiles, const RoutingProfile& profile,
                           const KiCadDesignRules& rules, bool native_stack,
                           const std::shared_ptr<const int>& revision) {
    auto binding = std::make_shared<const TraceProfileBinding>(
        TraceProfileBinding{revision, profile, rules, profiles, native_stack});
    for (auto& entry : profiles) entry.second.binding = binding;
}

}  // namespace detail

namespace {
constexpr double gap_tolerance_um = 0.002;

// A minimum distance at a single point cannot certify a differential line.
// Project the parallel parts of the other leg onto each segment. The union
// must cover the segment, even when KiCad splits a straight run on reload.
void check_coupling(const KiCadSegment& segment, const std::vector<const KiCadSegment*>& mate, double pitch) {
    const auto delta = segment.end_um - segment.start_um;
    const double length = norm(delta);
    const auto axis = delta * (1 / length);
    std::vector<std::pair<double, double>> spans;
    for (const auto* other : mate) {
        const auto a = other->start_um - segment.start_um;
        const auto b = other->end_um - segment.start_um;
        if (dist_segment_segment(segment.start_um, segment.end_um, other->start_um, other->end_um) <
            pitch - gap_tolerance_um)
            throw std::invalid_argument("pair gap below profile");
        if (std::abs(std::abs(cross(axis, a)) - pitch) > gap_tolerance_um ||
            std::abs(std::abs(cross(axis, b)) - pitch) > gap_tolerance_um) continue;
        const double left = dot(axis, a), right = dot(axis, b);
        spans.emplace_back(std::min(left, right), std::max(left, right));
    }
    std::sort(spans.begin(), spans.end());
    double covered = 0;
    for (const auto& [lo, hi] : spans) {
        if (lo > covered + gap_tolerance_um) break;
        covered = std::max(covered, hi);
    }
    if (spans.empty() || covered + gap_tolerance_um < length)
        throw std::invalid_argument("pair does not maintain profile gap");
}

void check_binding(const KiCadPcb& board, const SignalTraceProfiles& profiles,
                   const TraceProfileBinding& binding, const KiCadDesignRules* rules) {
    if (binding.revision.expired()) throw std::invalid_argument("stale workbook revision");
    if (binding.native_stack && !board.stackup.has_stackup)
        throw std::invalid_argument("native stack removed");
    detail::check_profile_stack(board, binding.profile);
    for (const auto& [scope, rate] : binding.expected) {
        const auto it = profiles.find(scope);
        if (it == profiles.end() || it->second.binding.get() != &binding ||
            it->second.width_um != rate.width_um || it->second.ps_per_mm != rate.ps_per_mm ||
            it->second.effective_er != rate.effective_er || it->second.mate != rate.mate ||
            it->second.gap_um != rate.gap_um)
            throw std::invalid_argument("changed profile rate or scope");
        if (!rules) continue;
        const auto& old = binding.rules;
        auto classes = rules->net_classes_for_net(scope.first);
        if (classes.empty()) classes.push_back("Default");
        if (old.board_rules.min_track_width_um != rules->board_rules.min_track_width_um ||
            old.board_rules.min_clearance_um != rules->board_rules.min_clearance_um ||
            old.layer_constraints != rules->layer_constraints || old.custom_rules != rules->custom_rules ||
            old.net_classes_for_net(scope.first) != classes)
            throw std::invalid_argument("profile rules changed for " + scope.first);
        for (const auto& name : classes) {
            const auto* before = old.find_net_class(name);
            const auto* after = rules->find_net_class(name);
            KiCadNetClass implicit;
            implicit.name = "Default";
            if (!before || *before != (after ? *after : implicit))
                throw std::invalid_argument("profile class changed for " + scope.first);
        }
    }
}
}  // namespace

std::map<std::string, ProfileDelay> measure_profile_copper(
    const KiCadPcb& board, const SignalTraceProfiles& profiles, const KiCadDesignRules* rules) {
    std::map<std::string, ProfileDelay> delays;
    for (const auto& [scope, rate] : profiles) {
        const auto& [net, layer] = scope;
        if (!rate.binding || !rate.binding->expected.contains(scope))
            throw std::invalid_argument("missing profile binding for " + net);
        check_binding(board, profiles, *rate.binding, rules);
        const auto segments = board.segments_on_net(net);
        if (segments.empty() || !board.vias_on_net(net).empty() || !board.arcs_on_net(net).empty() ||
            !(rate.ps_per_mm > 0) || !std::isfinite(rate.ps_per_mm) || !(rate.effective_er >= 1) ||
            !std::isfinite(rate.effective_er) || !(rate.width_um > 0))
            throw std::invalid_argument("incomplete or unsupported profile path for " + net);
        const auto mate = rate.mate.empty() ? std::vector<const KiCadSegment*>{} : board.segments_on_net(rate.mate);
        double length = 0;
        for (const auto* segment : segments) {
            const double piece = norm(segment->end_um - segment->start_um);
            if (segment->layer != layer || !(std::abs(segment->width_um - rate.width_um) <= 1e-6) || !(piece > 0))
                throw std::invalid_argument("profile width or layer changed for " + net);
            if (!rate.mate.empty()) check_coupling(*segment, mate, rate.width_um + rate.gap_um);
            length += piece / 1000;
        }
        if (!verify_length_matched_board_connectivity(board, net))
            throw std::invalid_argument("disconnected profile route for " + net);
        ProfileDelay delay{length, length * rate.ps_per_mm, {}};
        if (rate.binding->profile.weave_bound_ps_per_mm > 0) {
            const auto bound = length * rate.binding->profile.weave_bound_ps_per_mm;
            delay.weave_range_ps = {delay.nominal_ps - bound, delay.nominal_ps + bound};
        }
        delays.emplace(net, delay);
    }
    return delays;
}

void ConstraintWorkbook::check_profile_limits(const DruRuleEngine& engine, int net, const RoutingProfile& profile,
                                              const ProfileGeometry& solved) const {
    const int layer = engine.layer_index(profile.layer);
    const auto width = engine.explain_rule(WidthQuery{net, layer, DruItemType::Track, {}, {}});
    if (width.effective.conflict || width.effective.effective_um != solved.width_um)
        throw std::invalid_argument("profile width conflicts with " + width.effective.source_name);
    // A later optimum can replace the winning rule without carrying its minimum.
    for (const auto& rule : width.candidates) {
        if (rule.status != "winner" && rule.status != "overridden") continue;
        if (rule.min_um.value_or(0) > solved.width_um || rule.max_um.value_or(kMaxLengthUm) < solved.width_um)
            throw std::invalid_argument("profile width outside " + rule.name);
    }
    for (const auto& name : engine.net_classes_for(net)) {
        const auto* nc = rules_.find_net_class(name);
        if (nc && nc->clearance_um.value_or(0) > solved.gap_um)
            throw std::invalid_argument("profile gap below class clearance for " + name);
        for (const auto& [cell, minimum] : floors_) {
            if (cell.row != name || !cell.other.empty() || (!cell.layer.empty() && cell.layer != profile.layer))
                continue;
            if ((cell.field == "width" && minimum > solved.width_um) ||
                ((cell.field == "diff_pair_gap" || cell.field == "clearance") && minimum > solved.gap_um))
                throw std::invalid_argument("profile below protected floor " + reference(cell));
        }
    }
}

ProfileRoute ConstraintWorkbook::route_profile(std::string_view net, std::string_view layer,
                                               const StackupModel& current, std::optional<DiffPairIntent> pair,
                                               int threads) const {
    ProfileRoute result;
    result.profiles = bind_profile(net, layer, current, pair ? &*pair : nullptr);
    const auto& rules = profile_rules();
    for (const auto& entry : result.profiles) {
        const auto& name = entry.first.first;
        if (!board_.segments_on_net(name).empty() || !board_.vias_on_net(name).empty() ||
            !board_.arcs_on_net(name).empty() || board_.pads_on_net(name).size() != 2)
            throw std::invalid_argument("profile routing needs two unrouted pads per net");
    }
    if (pair) {
        DiffPairRouteOptions options;
        options.allow_vias = false;
        options.gap_tolerance_um = gap_tolerance_um;
        const auto route = route_diff_pair(board_, *pair, rules, options, &result.board_text);
        if (!route.routed)
            throw std::invalid_argument(route.refusal_reasons.empty() ? "cannot route profiled pair"
                                                                     : route.refusal_reasons.front());
    } else {
        auto model = make_native_board_for_routing(read_kicad_input(board_.serialize(), "profile.kicad_pcb"), rules);
        auto& board = model.board;
        auto& trace = board.nets.at(board.net_index(std::string(net)));
        trace.width = trace.min_width = result.profiles.begin()->second.width_um;
        auto options = model.options();
        options.dru_engine = &engine();
        options.threads = threads;
        options.only_nets = {trace.name};
        options.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, trace.name, {std::string(layer)}});
        const auto route = route_board(board, options);
        if (route.connections_routed != 1 || !verify_routes(board, route, options).empty())
            throw std::invalid_argument("cannot route profiled trace");
        result.board_text = write_routed_kicad_pcb(board, route, model.pcb);
    }
    const auto loaded = read_kicad_pcb(result.board_text);
    result.delays = measure_profile_copper(loaded, result.profiles);
    return result;
}
}  // namespace kr
