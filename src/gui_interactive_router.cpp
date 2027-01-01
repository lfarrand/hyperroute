// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_interactive_router.hpp"

#include "kr/constraint_workbook.hpp"
#include "kr/copper_connected.hpp"
#include "kr/interactive_gloss.hpp"
#include "kr/loop_removal.hpp"
#include "kr/topological_sketch_router.hpp"
#include "kr/zone_fill_check.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
Vec2 flip(Vec2 p) { return {p.x, -p.y}; }
Vec2 snap(Vec2 p) {
    if (!valid_length_um(std::abs(p.x)) || !valid_length_um(std::abs(p.y)))
        throw std::invalid_argument("The point is outside the board coordinate range.");
    return {std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000};
}

NativeBoardModel load(const GuiDesign& d) {
    auto rules = d.project ? parse_kicad_project_rules(*d.project) : KiCadDesignRules{};
    if (d.rules) rules.custom_rules = parse_kicad_dru_rules(*d.rules, &rules.warnings);
    auto model = make_native_board_for_routing(read_kicad_input(d.board, "canvas.kicad_pcb"), rules, d.rules.value_or(""));
    const auto layers = model.pcb.copper_layer_names();
    for (std::size_t i = 0; i < layers.size(); ++i) model.board.layers.at(i).name = layers[i];
    return model;
}

void protect_planes(Board& b) {
    for (const auto& plane : b.planes) {
        auto& area = b.keepouts.emplace_back();
        area.allowed_net = plane.net;
        area.layer = plane.layer;
        area.shape = Shape::polygon(plane.outline, plane.windows);
    }
}

KiCadDesignRules copper_limits(const KiCadDesignRules& rules, const Board& routing, const RouterOptions& options) {
    // The trial engine cannot evaluate rule conditions. Use the largest
    // applicable lower bound even when the rule has a narrower scope.
    auto limits = rules;
    auto& floor = limits.board_rules.min_clearance_um;
    auto raise = [&](double um) { floor = std::max(floor.value_or(0), um); };
    raise(routing.default_clearance);
    for (const auto& n : routing.nets) raise(n.clearance);
    for (const auto& r : rules.layer_constraints) raise(r.min_clearance_um.value_or(0));
    for (const auto& r : rules.custom_rules)
        for (const auto& c : r.constraints)
            if (c.kind == "clearance" || c.kind == "physical_clearance") raise(c.min_um.value_or(0));
    *floor += options.clearance_margin_um;
    return limits;
}

bool protected_track(const KiCadPcb& pcb, const KiCadSegment& s) {
    const auto& item = pcb.root.items.at(s.top_level_index);
    if (s.locked || item.find("KeepLoop")) return true;
    for (const auto* p : item.find_all("property"))
        if (p->atom_at(1) == "KeepLoop") return true;
    return false;
}

void append(KiCadEditSet& edits, const Board& b, int net, const RoutedWire& w) {
    for (std::size_t i = 1; i < w.pts.size(); ++i) {
        auto& s = edits.add_segments.emplace_back();
        s.start_um = flip(w.pts[i - 1]);
        s.end_um = flip(w.pts[i]);
        s.width_um = w.width;
        s.net_name = b.nets.at(net).name;
        s.layer = b.layers.at(w.layer).name;
    }
}
}  // namespace

std::optional<RouteAnchor> route_anchor(const KiCadPcb& pcb, const std::string& layer, Vec2 cursor,
                                        double radius, const std::string& net) {
    std::optional<RouteAnchor> hit;
    auto consider = [&](const std::string& name, Vec2 point) {
        const double distance = norm(point - cursor);
        if (name.empty() || (!net.empty() && name != net) || distance > radius || (hit && distance == radius)) return;
        hit = {name, point};
        radius = distance;
    };
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            if (pad.on_layer(layer)) consider(pad.net_name, pad.position_um);
    for (const auto& v : pcb.vias)
        if (v.spans_layer(layer)) consider(v.net_name, v.position_um);
    auto track = [&](const KiCadSegment& s) {
        if (s.layer != layer) return;
        consider(s.net_name, s.start_um);
        consider(s.net_name, s.end_um);
    };
    for (const auto& s : pcb.segments) track(s);
    for (const auto& a : pcb.arcs) track(a);
    return hit;
}

// Keep the timing inputs separate from the routing model. Copy only the pair
// and its series nets when the operator starts a route.
struct GuiInteractiveRouter::TimingModel {
    KiCadPcb board;
    DiffPairIntent pair;
    RouteTimingLimits limits;
    std::optional<XSignalSpec> p, n;
    bool valid = true;

    TimingModel(const KiCadPcb& pcb, DiffPairIntent intent, Vec2 start) : pair(std::move(intent)) {
        for (const auto& declared : read_pair_intents_from_pcb(pcb))
            if (declared.net_p == pair.net_p && declared.net_n == pair.net_n) pair = declared;
        if (!resolve_pair_endpoints(pcb, pair)) {
            valid = false;
            return;
        }
        if (norm(pair.load_p->position_um - start) < 0.001) {
            std::swap(pair.source_p, pair.load_p);
            std::swap(pair.source_n, pair.load_n);
        }
        std::set<std::string> nets{pair.net_p, pair.net_n};
        limits.static_ps = pair.budgets.skew_limit_ps;
        limits.static_um = pair.budgets.skew_limit_um;
        auto tighten = [](auto& limit, std::optional<double> value) {
            if (value && (!limit || *value < *limit)) limit = value;
        };
        for (const auto& signal : read_xsignals_from_pcb(pcb)) {
            if (signal.diff_pair_name != pair.name || signal.polarity == XSignalPolarity::SingleEnded) continue;
            auto& leg = signal.polarity == XSignalPolarity::Positive ? p : n;
            if (leg) valid = false;
            leg = signal;
            for (const auto& part : signal.series_components) {
                if (const auto* fp = pcb.find_footprint(part.ref))
                    for (const auto& pad : fp->pads) nets.insert(pad.net_name);
            }
            tighten(limits.max_ps, signal.budget.max_delay_ps);
            tighten(limits.relative_ps, signal.budget.group_tolerance_ps);
            tighten(limits.static_ps, signal.budget.intra_pair_skew_ps);
            if (signal.budget.intra_pair_skew_mm) tighten(limits.static_um, *signal.budget.intra_pair_skew_mm * 1000);
        }
        if (bool(p) != bool(n)) valid = false;
        for (const auto& group : read_xsignal_groups_from_pcb(pcb)) {
            auto member = [&](const auto& leg) {
                return leg && (leg->group_name == group.name ||
                    std::ranges::find(group.xsignal_names, leg->name) != group.xsignal_names.end());
            };
            if (!member(p) || !member(n)) continue;
            if (limits.target_ps && group.target_delay_ps && limits.target_ps != group.target_delay_ps) valid = false;
            if (group.target_delay_ps) limits.target_ps = group.target_delay_ps;
            tighten(limits.relative_ps, group.tolerance_ps);
            tighten(limits.static_ps, group.intra_pair_skew_ps);
            if (group.intra_pair_skew_mm) tighten(limits.static_um, *group.intra_pair_skew_mm * 1000);
        }
        limits.dynamic.tolerance_ps = limits.static_ps;
        limits.dynamic.tolerance_um = limits.static_um;
        for (const auto& property : pcb.properties) {
            auto read = [&](const std::string& key, auto& field) {
                if (property.key != key + pair.net_p) return;
                const auto* begin = property.value.data();
                const auto* end = begin + property.value.size();
                double value = 0;
                const auto number = std::from_chars(begin, end, value);
                if (number.ec != std::errc{} || number.ptr != end || !std::isfinite(value) || value < 0)
                    valid = false;
                else field = value;
            };
            read("hyperroute.phase_window_um.", limits.dynamic.window_um);
            read("hyperroute.phase_limit_ps.", limits.dynamic.tolerance_ps);
            read("hyperroute.phase_limit_um.", limits.dynamic.tolerance_um);
        }
        board.layers = pcb.layers;
        board.stackup = pcb.stackup;
        board.properties = pcb.properties;
        for (const auto& fp : pcb.footprints)
            if (std::ranges::any_of(fp.pads, [&](const auto& pad) { return nets.contains(pad.net_name); }))
                board.footprints.push_back(fp);
        for (const auto& net : pcb.nets) if (nets.contains(net.name)) board.nets.push_back(net);
        for (const auto& s : pcb.segments) if (nets.contains(s.net_name)) board.segments.push_back(s);
        for (const auto& a : pcb.arcs) if (nets.contains(a.net_name)) board.arcs.push_back(a);
        for (const auto& v : pcb.vias) if (nets.contains(v.net_name)) board.vias.push_back(v);
    }

    RouteTimingHud measure(const KiCadEditSet& edits) const {
        if (!valid) {
            RouteTimingHud unavailable;
            unavailable.phase.reason = "Check the pair, group and phase properties.";
            return unavailable;
        }
        auto trial = board;
        auto removed = [&](const auto& item) {
            const auto& ids = edits.remove_top_level_indices;
            return std::ranges::find(ids, item.top_level_index) != ids.end();
        };
        std::erase_if(trial.segments, removed);
        std::erase_if(trial.arcs, removed);
        // Move the load contact to the cursor only in the measurement copy.
        // Retain both package delays for the projected end-to-end measurement.
        for (const auto& s : edits.add_segments) {
            trial.segments.push_back(s);
            const auto& load = s.net_name == pair.net_p ? pair.load_p : pair.load_n;
            for (auto& fp : trial.footprints)
                for (auto& pad : fp.pads)
                    if (pad.footprint_ref == load->footprint_ref && pad.pad_number == load->pad_number) {
                        pad.position_um = s.end_um;
                        pad.copper_layers = {s.layer};
                    }
        }
        if (p && n) return route_timing_hud(inspect_xsignal_phase(trial, *p, *n, limits.dynamic), limits);
        DiffPairInspectOptions options;
        options.dynamic_phase = limits.dynamic;
        options.sample_step_um = std::numeric_limits<double>::max();
        return route_timing_hud(*inspect_diff_pair(trial, pair, nullptr, options).dynamic_phase, limits);
    }
};

GuiInteractiveRouter::GuiInteractiveRouter(const GuiSnapshot& snapshot, RouteAnchor start, bool pair, int threads)
    : revision_(snapshot.revision), source_(snapshot.design), start_(std::move(start)),
      model_(load(*snapshot.design)), threads_(threads) {
    start_.point = snap(start_.point);
    const auto& pcb = model_.pcb;
    auto& b = layout_.board;
    b = std::move(model_.board);
    if (!b.planes.empty()) {
        copper_ = std::make_unique<zone::IncrementalCopperHealer>(std::max(1, threads));
        const auto limits = copper_limits(model_.rules, b, model_.options());
        auto fixed = pcb;
        fixed.segments.clear();
        fixed.arcs.clear();
        fixed_copper_ = zone::trial_board(fixed, limits);
        track_clearance_ = std::llround(*limits.board_rules.min_clearance_um * 1000);
        copper_->update(copper_sample({}));
    }
    if (b.net_index(start_.net) < 0) throw std::invalid_argument("Select a net.");
    // Use real arcs in the contact graph. The native model uses enclosing chords.
    b.fixed_wires.resize(pcb.segments.size());
    for (std::size_t i = 0; i < pcb.segments.size(); ++i)
        b.fixed_wires[i].locked = protected_track(pcb, pcb.segments[i]);
    for (const auto& a : pcb.arcs)
        layout_.arcs.push_back({b.net_index(a.net_name), {b.layer_index(a.layer), a.width_um, flip(a.start_um),
                                flip(a.mid_um), flip(a.end_um)}, protected_track(pcb, a)});

    std::optional<DiffPairIntent> intent;
    if (pair) {
        for (const auto& candidate : discover_diff_pairs_by_name(pcb))
            if (candidate.net_p == start_.net) intent = candidate;
        if (!intent) throw std::invalid_argument("Start on the positive net of a pair.");
        mate_ = intent->net_n;
        timing_model_ = std::make_shared<TimingModel>(pcb, *intent, start_.point);
    }
    std::vector<RoutingProfile> profiles;
    for (const auto& p : pcb.properties) {
        if (p.key == "KeepLoop" || p.key.starts_with("KeepLoop.")) {
            for (auto& n : b.nets)
                if (p.value == n.name || p.key == "KeepLoop." + n.name || p.value == "*") n.class_name += ",KeepLoop";
        }
        if (p.key.starts_with("RoutingProfile.")) profiles.push_back(RoutingProfile::from_json(p.value));
    }
    // The canvas can replace only straight segments during a push.
    for (auto& v : b.fixed_vias) v.locked = true;
    for (auto& w : b.fixed_wires)
        if (w.net < 0 || keep_loop(b, w.net) || b.layers.at(w.layer).power) w.locked = true;
    if (profiles.empty() && !pair) return;
    ConstraintWorkbook book(pcb, model_.rules);
    std::set<std::pair<std::string, std::string>> scopes;
    for (const auto& profile : profiles) {
        if (!scopes.emplace(profile.net_class, profile.layer).second ||
            profile.stack.to_json() != profiles.front().stack.to_json())
            throw std::invalid_argument("Conflicting routing profiles.");
        const auto preview = book.preview_profile(profile);
        if (!book.commit(preview)) throw std::invalid_argument(preview.error);
    }
    const auto classes = model_.rules.net_classes_for_net(start_.net);
    for (const auto& profile : profiles) {
        const auto& layer = profile.layer;
        if (std::ranges::find(classes, profile.net_class) == classes.end() &&
            !(classes.empty() && profile.net_class == "Default")) continue;
        // The binder restricts the output intent to this layer.
        auto leg = intent;
        const auto rates = book.bind_profile(start_.net, layer, profile.stack, leg ? &*leg : nullptr);
        const auto& rate = rates.at({start_.net, layer});
        const auto g = book.profile(start_.net, layer, profile.stack);
        auto& reading = bindings_[layer];
        reading.status = impedance::Status::Pass;
        reading.width_um = rate.width_um;
        if (pair) reading.gap_um = rate.gap_um;
        reading.ohms = (pair ? g.pair : g.single).impedance_ohm;
    }
}

zone::Board GuiInteractiveRouter::copper_sample(const KiCadEditSet& edits) const {
    auto sample = fixed_copper_;
    const std::set<std::size_t> removed(edits.remove_top_level_indices.begin(), edits.remove_top_level_indices.end());
    auto add = [&](const KiCadSegment& s) { zone::add_trial_track(sample, s, track_clearance_); };
    for (const auto& s : model_.pcb.segments)
        if (!removed.contains(s.top_level_index)) add(s);
    for (const auto& s : edits.add_segments) add(s);
    for (const auto& a : model_.pcb.arcs)
        if (!removed.contains(a.top_level_index))
            for (const auto& s : a.chords(true)) add(s);
    for (const auto& a : edits.add_arcs)
        for (const auto& s : a.chords(true)) add(s);
    return sample;
}

impedance::Reading GuiInteractiveRouter::dimensions(const std::string& layer) const {
    const auto& b = layout_.board;
    if (b.layer_index(layer) < 0) throw std::invalid_argument("Select a copper layer.");
    if (bindings_.contains(layer)) return bindings_.at(layer);
    if (!bindings_.empty() || !mate_.empty()) throw std::invalid_argument("No routing profile for this layer.");
    impedance::Reading reading;
    reading.width_um = b.nets.at(b.net_index(start_.net)).width;
    return reading;
}

const KiCadEditSet& GuiInteractiveRouter::preview(const std::string& layer, Vec2 end, const CanvasRoute& request) {
    draft_.reset();
    timing_ = {};
    const auto& pcb = model_.pcb;
    const auto& b = layout_.board;
    const auto size = dimensions(layer);
    const int li = b.layer_index(layer);
    auto options = model_.options();
    options.threads = threads_;
    auto old = layout_;
    // Let the pour part around the new route. Keep the original plane list
    // for loop protection. Check the saved polygons before commit.
    if (copper_) old.board.planes.clear();
    for (auto& a : old.arcs) a.locked = true;

    KiCadEditSet edits;
    auto remove = [&](PnsId id) {
        const KiCadSegment& s = id.kind == PnsKind::Track ? pcb.segments.at(id.index) : pcb.arcs.at(id.index);
        edits.remove_top_level_indices.push_back(s.top_level_index);
    };
    auto leg = [&](const std::string& name, Vec2 from, Vec2 to) {
        const int net = b.net_index(name);
        if (net < 0 || !route_anchor(pcb, layer, from, 0.0001, name) || norm(from - to) < 0.001)
            throw std::invalid_argument("Start on copper on the active layer.");
        NetRoute added;
        if (request.arc) {
            if (request.corners.size() != 1 || size.gap_um) throw std::invalid_argument("Select one arc midpoint.");
            auto& arc = edits.add_arcs.emplace_back();
            arc.start_um = from;
            arc.mid_um = snap(request.corners.front());
            arc.end_um = to;
            arc.net_name = name;
            arc.layer = layer;
            arc.width_um = size.width_um;
            if (cross(arc.mid_um - from, to - from) == 0) throw std::invalid_argument("Invalid arc.");
            added.arcs.push_back({li, arc.width_um, flip(from), flip(arc.mid_um), flip(to)});
        } else {
            FixedWire wire{net, li, size.width_um, {flip(from)}};
            for (auto p : request.corners) wire.pts.push_back(flip(snap(p)));
            wire.pts.push_back(flip(to));
            PnsShoveEngine engine(old, {}, options);
            const auto sample = engine.preview_insert(wire, request.mode);
            if (!sample.legal()) throw std::invalid_argument("The route is blocked.");
            const auto& shown = engine.shown().board.fixed_wires;
            for (auto id : sample.moved) {
                if (id.kind != PnsKind::Track) throw std::invalid_argument("Only a track can move.");
                if (id.index == b.fixed_wires.size()) continue;
                const auto& w = shown.at(id.index);
                if (size.gap_um) throw std::invalid_argument("The pair needs a clear path.");
                remove(id);
                append(edits, b, w.net, {w.layer, w.width, w.pts});
                old.board.fixed_wires.at(id.index) = w;
            }
            added.wires.push_back({li, wire.width, shown.back().pts});
            if (size.gap_um && shown.back().pts.size() != 2) throw std::invalid_argument("Keep the pair straight.");
            if (request.gloss && !size.gap_um && !keep_loop(b, net)) {
                RouteResult trial;
                trial.nets.resize(b.nets.size());
                trial.nets[net] = added;
                for (const auto& a : old.arcs) trial.nets.at(a.net).arcs.push_back(a.arc);
                InteractiveGlossEngine gloss(old.board, trial, options, {}, &pcb);
                GlossSelection selection;
                selection.tracks.insert({net, 0});
                if (gloss.apply_gloss(selection).accepted) added.wires = gloss.routes().nets[net].wires;
            }
            append(edits, b, net, added.wires.front());
        }
        for (auto id : redundant_path(layout_, net, added)) remove(id);
    };

    end = snap(end);
    leg(start_.net, start_.point, end);
    if (size.gap_um) {
        const auto axis = end - start_.point;
        const double pitch = size.width_um + *size.gap_um;
        const Vec2 offset = Vec2{-axis.y, axis.x} * (pitch / norm(axis));
        auto shift = snap(offset);
        if (!route_anchor(pcb, layer, start_.point + shift, 0.0001, mate_)) shift = shift * -1;
        if (std::abs(cross(axis, shift)) / norm(axis) + 1e-6 < pitch)
            throw std::invalid_argument("The rounded gap is too small.");
        leg(mate_, start_.point + shift, end + shift);
    }
    if (copper_) copper_->update(copper_sample(edits), request.copper_rules);
    if (timing_model_) timing_ = timing_model_->measure(edits);
    draft_ = std::move(edits);
    return *draft_;
}

ViaStamp GuiInteractiveRouter::preview_vias(const std::string& from, const std::string& to,
                                             std::optional<ViaStructureKind> kind) {
    reject();
    const auto lib = HdiViaTemplates::from_board(model_.pcb);
    const auto& b = layout_.board;
    const ViaOffset cursor{static_cast<int>(std::round(start_.point.x * 1000)),
                           static_cast<int>(std::round(start_.point.y * 1000))};
    LayerSwitch request{b.layer_index(from), b.layer_index(to), cursor, start_.net, mate_, lib.reference, kind};
    auto options = model_.options();
    options.threads = threads_;
    auto stamp = lib.preview(model_.pcb, layout_, model_.rules.board_rules, options, request);
    draft_ = stamp.edits;
    return stamp;
}

void GuiInteractiveRouter::commit(GuiDocument& document) {
    const auto current = document.snapshot().design;
    if (!draft_ || document.revision() != revision_ || current->board != source_->board ||
        current->project != source_->project || current->rules != source_->rules)
        throw std::logic_error("Start the route again.");
    auto edits = std::move(*draft_);
    draft_.reset();
    // The HDI preview checked the complete writeback on this revision.
    if (edits.add_vias.empty()) verify_edits(edits, copper_.get());
    publish(document, std::move(edits));
}

void GuiInteractiveRouter::publish(GuiDocument& document, KiCadEditSet edits) {
    GuiCommand command;
    command.base_revision = revision_;
    command.edits = std::move(edits);
    document.stage(command);
    try {
        document.accept();
    } catch (...) {
        document.cancel();
        throw;
    }
}

std::string GuiInteractiveRouter::checked_tracks(std::vector<KiCadSegment> tracks,
                                                  zone::IncrementalCopperHealer& healer) const {
    KiCadEditSet edits;
    edits.add_segments = std::move(tracks);
    if (copper_) healer.update(copper_sample(edits));
    if (edits.add_segments.empty()) return source_->board;
    return verify_edits(edits, copper_ ? &healer : nullptr).raw_text;
}

KiCadPcb GuiInteractiveRouter::verify_edits(KiCadEditSet& edits,
                                           const zone::IncrementalCopperHealer* healer) const {
    const auto& b = layout_.board;
    const auto& pcb = model_.pcb;
    // Verify the actual file coordinates. Check changed runs against the
    // old copper and against each other, including all shove victims.
    if (healer) zone::append_healed_fills(pcb, healer->board(), healer->fills(), edits);
    auto readback = read_kicad_pcb(pcb.write_with_edits(edits), UnknownBoardToken::Preserve);
    RouteResult before, trial;
    before.nets.resize(b.nets.size());
    for (const auto& a : layout_.arcs) before.nets.at(a.net).arcs.push_back(a.arc);
    trial.nets.resize(b.nets.size());
    trial.fixed_wire_removed.resize(b.fixed_wires.size());
    std::set<int> changed;
    const std::set<std::size_t> removed(edits.remove_top_level_indices.begin(), edits.remove_top_level_indices.end());
    if (readback.segments.size() + readback.arcs.size() + removed.size() !=
        pcb.segments.size() + pcb.arcs.size() + edits.add_segments.size() + edits.add_arcs.size() ||
        readback.segments.size() < edits.add_segments.size())
        throw std::invalid_argument("The track count changed during writeback.");
    for (std::size_t i = 0; i < pcb.segments.size(); ++i)
        if (removed.contains(pcb.segments[i].top_level_index)) trial.fixed_wire_removed[i] = 1;
    for (std::size_t i = readback.segments.size() - edits.add_segments.size(); i < readback.segments.size(); ++i) {
        const auto& s = readback.segments[i];
        const int n = b.net_index(s.net_name);
        if (s.length_um() < kZeroGap) throw std::invalid_argument("The track has zero length.");
        trial.nets.at(n).wires.push_back({b.layer_index(s.layer), s.width_um, {flip(s.start_um), flip(s.end_um)}});
        changed.insert(n);
    }
    for (const auto& a : readback.arcs) {
        const int n = b.net_index(a.net_name);
        trial.nets.at(n).arcs.push_back({b.layer_index(a.layer), a.width_um, flip(a.start_um), flip(a.mid_um), flip(a.end_um)});
    }
    changed.insert(b.net_index(start_.net));
    auto options = model_.options();
    options.threads = threads_;
    auto check = b;
    if (healer) {
        if (check_zone_fills(readback).has_stale_fills())
            throw std::invalid_argument("The healed copper touches another net.");
        for (const auto& zone : readback.zones) {
            for (const auto& poly : zone.filled_polygons) {
                auto& area = check.keepouts.emplace_back();
                area.allowed_net = b.net_index(zone.net_name);
                area.layer = b.layer_index(poly.layer);
                std::vector<Vec2> points;
                for (auto p : poly.pts_um) points.push_back(flip(p));
                area.shape = Shape::polygon(points);
            }
        }
    }
    const auto violations = verify_routes(check, trial, options);
    if (!violations.empty()) throw std::invalid_argument(violations.front().what);
    for (int n : changed)
        if (!route_tidy_connectivity_preserved(b, before, trial, n) || !copper_connected(b, trial, n, true))
            throw std::invalid_argument("The net has an open connection.");
    return readback;
}

void GuiTrunkRouter::preview(const GuiSnapshot& source, const std::string& layer,
                             const std::vector<RouteAnchor>& starts, const std::vector<Vec2>& stroke,
                             int threads) {
    prepare(source, starts, {{-1, layer, stroke}}, threads, false);
}

void GuiTrunkRouter::preview_sketch(const GuiSnapshot& source, const std::vector<RouteAnchor>& starts,
                                    const std::vector<CanvasTrunk>& trunks, int threads) {
    prepare(source, starts, trunks, threads, true);
}

void GuiTrunkRouter::prepare(const GuiSnapshot& source, const std::vector<RouteAnchor>& starts,
                            const std::vector<CanvasTrunk>& trunks, int threads, bool sketch) {
    reject();
    if (starts.size() < 2 || starts.size() > 64 || trunks.empty())
        throw std::invalid_argument("Select 2 to 64 nets and draw a stroke.");
    auto model = load(*source.design);
    auto& b = model.board;
    const auto& pcb = model.pcb;
    protect_planes(b);
    ScribbleStroke request;
    SketchPlan plan;
    std::vector<bool> leaf(trunks.size(), true);
    for (std::size_t i = 0; i < trunks.size(); ++i) {
        const auto& t = trunks[i];
        const int layer = b.layer_index(t.layer);
        if (layer < 0 || b.layers[layer].power) throw std::invalid_argument("Select a signal layer.");
        if (t.guide.size() < 2 || (i == 0 ? t.parent != -1 : t.parent < 0 || std::size_t(t.parent) >= i))
            throw std::invalid_argument("Draw the root before its branches.");
        if (i) leaf[t.parent] = false;
        std::vector<Vec2> guide;
        for (auto p : t.guide) guide.push_back(flip(snap(p)));
        auto width = t.width_nm ? t.width_nm : std::numeric_limits<std::int32_t>::max();
        if (sketch) guide = simplify_trunk(guide, request.simplify_um);
        plan.trunks.push_back({t.parent, layer, std::move(guide), {width}});
    }
    request.layer = plan.trunks.front().layer;
    RouteResult before;
    before.nets.resize(b.nets.size());
    std::set<int> selected;
    for (const auto& start : starts) {
        const int n = b.net_index(start.net);
        const auto from = route_anchor(pcb, trunks.front().layer, snap(start.point), 0.001, start.net);
        if (n < 0 || !selected.insert(n).second || !from)
            throw std::invalid_argument("Select one source contact per net.");
        // Use the nearest leaf on the same net. Never change a pad assignment.
        std::size_t dest = 0;
        std::optional<RouteAnchor> target;
        double best = kMaxLengthUm;
        bool tied = false;
        for (std::size_t i = 0; i < trunks.size(); ++i) {
            if (!leaf[i]) continue;
            const auto end = trunks[i].guide.back();
            auto hit = route_anchor(pcb, trunks[i].layer, end, best, start.net);
            if (!hit || norm(hit->point - from->point) < 0.001) continue;
            const auto distance = norm(hit->point - end);
            tied = target && distance == best;
            best = distance;
            dest = i;
            target = hit;
        }
        if (tied) throw std::invalid_argument("Move the two branch ends apart.");
        if (!target || copper_connected(b, before, n, true))
            throw std::invalid_argument("Select open nets and end at the opposite front.");
        request.pins.push_back({n, flip(from->point), flip(target->point), request.layer, plan.trunks[dest].layer});
        plan.pins.push_back({request.pins.back(), dest});
    }
    auto options = model.options();
    options.threads = threads;
    set_trunk_rules(request, b, options);
    plan.rules = request.rules;
    for (int i = 0; i < static_cast<int>(b.layers.size()); ++i)
        if (i != request.layer && !b.layers[i].power) {
            plan.rules.bridge_layer = i;
            break;
        }
    request.guide = plan.trunks.front().guide;
    TopologicalSketchRouter router(b);
    const auto draft = sketch ? router.preview(plan) : router.preview(request);
    if (!draft.legal()) throw std::invalid_argument(draft.error);

    GuiCommand command;
    command.base_revision = source.revision;
    for (int net : draft.lane_order.front()) {
        for (const auto& wire : draft.routes.nets[net].wires)
            append(command.edits, b, net, wire);
        for (const auto& via : draft.routes.nets[net].vias)
            command.edits.add_vias.push_back(make_kicad_via(b, net, via.padstack, via.pos, true, &pcb));
    }

    // Check the file coordinates with the live project and custom rules.
    auto bytes = pcb.write_with_edits(command.edits);
    const auto copy = read_kicad_pcb(bytes, UnknownBoardToken::Preserve);
    const auto& added = command.edits.add_segments;
    if (added.empty() || copy.segments.size() != pcb.segments.size() + added.size())
        throw std::invalid_argument("The track count changed.");
    RouteResult trial;
    trial.nets.resize(b.nets.size());
    for (std::size_t i = 0; i < added.size(); ++i) {
        const auto& s = copy.segments[pcb.segments.size() + i];
        const auto& expected = added[i];
        if (s.layer != expected.layer || s.net_name != expected.net_name || s.length_um() < kZeroGap ||
            norm(s.start_um - expected.start_um) > kZeroGap || norm(s.end_um - expected.end_um) > kZeroGap ||
            std::abs(s.width_um - expected.width_um) > kZeroGap)
            throw std::invalid_argument("The board writer changed a lane.");
        trial.nets.at(b.net_index(s.net_name)).wires.push_back(
            {b.layer_index(s.layer), s.width_um, {flip(s.start_um), flip(s.end_um)}});
    }
    const auto& vias = command.edits.add_vias;
    if (copy.vias.size() != pcb.vias.size() + vias.size()) throw std::invalid_argument("The via count changed.");
    for (std::size_t i = 0; i < vias.size(); ++i) {
        const auto& v = copy.vias[pcb.vias.size() + i];
        const auto& expected = vias[i];
        if (v.net_name != expected.net_name || v.start_layer != expected.start_layer ||
            v.end_layer != expected.end_layer || v.via_type != expected.via_type ||
            norm(v.position_um - expected.position_um) > kZeroGap ||
            std::abs(v.size_um - expected.size_um) > kZeroGap || std::abs(v.drill_um - expected.drill_um) > kZeroGap)
            throw std::invalid_argument("The board writer changed a via.");
        const int net = b.net_index(v.net_name);
        trial.nets.at(net).vias.push_back({b.nets.at(net).via, flip(v.position_um)});
    }
    if (const auto errors = verify_routes(b, trial, options); !errors.empty())
        throw std::invalid_argument(errors.front().what);
    for (int n : selected)
        if (!copper_connected(b, trial, n, true)) throw std::invalid_argument("A net has an open connection.");
    verified_ = std::move(bytes);
    source_ = source.design;
    command_ = std::move(command);
}

void GuiTrunkRouter::commit(GuiDocument& document) {
    if (!source_ || document.revision() != command_.base_revision)
        throw std::logic_error("Draw a new stroke.");
    const auto current = document.snapshot().design;
    if (current->board != source_->board || current->rules != source_->rules || current->project != source_->project)
        throw std::logic_error("The board or rules changed.");
    document.stage(command_);
    try {
        if (document.preview()->board != verified_) throw std::logic_error("The preview changed.");
        document.accept();
    } catch (...) {
        document.cancel();
        throw;
    }
    reject();
}
}  // namespace kr
