// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/detour_via_explain.hpp"

#include "kr/copper_connected.hpp"
#include "kr/diagnose_opens.hpp"
#include "kr/input_sha256.hpp"
#include "kr/native_board_model.hpp"
#include "native_plan.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <locale>
#include <set>
#include <sstream>

namespace kr {
namespace {

using Nets = std::set<int>;
using Item = detail::StaticItem;

RouteResult empty_route(const Board& b) {
    RouteResult r;
    r.nets.resize(b.nets.size());
    return r;
}

void remove_nets(Board& b, const Nets& nets) {
    auto remove = [&](const auto& piece) { return nets.contains(piece.net); };
    std::erase_if(b.fixed_wires, remove);
    std::erase_if(b.fixed_vias, remove);
}

double cost(const Board& b, const Nets& nets) {
    double sum = 0;
    for (const auto& w : b.fixed_wires)
        if (nets.contains(w.net))
            for (std::size_t k = 1; k < w.pts.size(); ++k) sum += norm(w.pts[k] - w.pts[k - 1]);
    for (const auto& v : b.fixed_vias)
        if (nets.contains(v.net)) sum += 2000;
    return sum;
}

bool movable(const NativeBoardModel& m, int n) {
    const auto& b = m.board;
    if (n < 0 || b.nets[n].pads.size() != 2 || !m.pcb.arcs_on_net(b.nets[n].name).empty()) return false;
    for (int pad : b.nets[n].pads)
        if (b.pads[pad].copper.empty()) return false;
    for (const auto& w : b.fixed_wires)
        if (w.net == n && w.locked) return false;
    for (const auto& v : m.pcb.vias)
        if (v.net_name == b.nets[n].name && (v.locked || v.free || v.via_type != "through" ||
            !v.padstack_raw.empty() || !v.protection_raw.empty() || !v.backdrill_start_layer.empty() ||
            v.has_tertiary_drill())) return false;
    return copper_connected(b, empty_route(b), n, true);
}

// Use the complete original rule set. Discard the former target path before
// the connectivity test so that it cannot close a gap in the candidate.
bool replay(Board& copy, int n, const RoutedWire& candidate, const RouterOptions& opt) {
    remove_nets(copy, {n});
    auto r = empty_route(copy);
    r.nets[n].wires.push_back(candidate);
    return copper_connected(copy, r, n, true) && verify_routes(copy, r, opt).empty();
}

SpanHit identify(const Board& b, const detail::ClearanceHit& hit, int layer) {
    SpanHit h;
    h.layer = b.layers[layer].name;
    h.rule = std::string(hit.reason) == "contact" ? "copper clearance (contact)" : hit.reason;
    h.distance_um = hit.distance;
    h.required_um = hit.required;
    h.shortfall_um = std::max(0.0, hit.required - hit.distance);
    const auto* s = hit.item;
    if (!s) {
        h.object = "outline";
        return h;
    }
    if (s->net >= 0) h.net = b.nets[s->net].name;
    if (s->keepout_index >= 0) {
        h.object = "keepout";
        h.index = s->keepout_index;
        if (s->rule_area) h.rule = s->name.empty() ? "rule area" : "rule area " + s->name;
    } else if (s->kind == Item::Kind::Edge) {
        h.object = s->fixed_index >= 0 ? "edge" : "cutout";
        h.index = s->fixed_index >= 0 ? s->fixed_index : s->cutout_index;
        h.rule = "edge clearance";
    } else if (s->kind == Item::Kind::Pad) {
        h.index = s->pad_index >= 0 ? s->pad_index : s->pad_clearance_index;
        h.object = s->pad_index >= 0 ? "pad" : "pad clearance";
    } else {
        h.index = s->fixed_index;
        const bool via = s->is_fixed_via || s->drill > 0;
        h.object = via ? "via" : "track";
        h.locked = via ? b.fixed_vias.at(h.index).locked : b.fixed_wires.at(h.index).locked;
        if (s->drill > 0) h.rule = "hole clearance";
    }
    return h;
}

bool lift(Board& copy, const SpanHit& h, int layer) {
    const int i = h.index;
    if (i < 0) return false;
    if (h.object == "track") copy.fixed_wires.erase(copy.fixed_wires.begin() + i);
    else if (h.object == "via") copy.fixed_vias.erase(copy.fixed_vias.begin() + i);
    else if (h.object == "keepout") copy.keepouts.erase(copy.keepouts.begin() + i);
    else if (h.object == "pad") copy.pads[i].copper.clear();
    else if (h.object == "pad clearance") copy.pad_clearances.erase(copy.pad_clearances.begin() + i);
    else if (h.object == "edge") copy.boundaries.erase(copy.boundaries.begin() + i);
    else if (h.object == "cutout") copy.cutouts.erase(copy.cutouts.begin() + i);
    else if (h.object == "pad layer") {
        auto& lands = copy.pads[i].copper;
        lands.push_back({layer, lands.front().shape});
    } else return false;
    return true;
}

struct Trial {
    const GuiDesign& source;
    const NativeBoardModel& model;
    const RouterOptions& opt;
    SpanWitness& result;
    int target;

    bool stop() const {
        if (opt.cancel && opt.cancel()) {
            result.status = SpanStatus::Cancelled;
            result.reason = "Cancelled.";
            return true;
        }
        return false;
    }

    // Keep all other constraints, even those in the same rule. The indices
    // are byte offsets in the original custom rule file.
    void probe_rules(int layer) {
        if (!source.rules) return;
        for (const auto& form : parse_kicad_sexpr_list(*source.rules)) {
            if (form.head() != "rule") continue;
            const auto clauses = form.find_all("constraint");
            for (const auto* clause : clauses) {
                if (stop()) return;
                const auto& omit = clauses.size() == 1 ? form : *clause;
                auto reduced = *source.rules;
                reduced.erase(omit.byte_start, omit.byte_end - omit.byte_start);
                auto copy = native_board_snapshot(source.board, source.project.value_or(""), reduced);
                const auto rules = copy.options();
                if (!replay(copy.board, target, result.candidate, rules)) continue;
                SpanHit h;
                if (result.hits.size() == 1) h = result.hits.front();
                h.index = static_cast<int>(clause->byte_start);
                h.object = "custom rule";
                h.rule = form.atom_at(1) + " / " + clause->atom_at(1);
                h.layer = model.board.layers[layer].name;
                h.necessary = true;
                h.locked = false;
                result.hits.push_back(std::move(h));
            }
        }
    }

    // A contact is an observation. Only a successful single lift proves necessity.
    Nets inspect(int layer, bool common) {
        const auto& b = model.board;
        const auto& net = b.nets[target];
        const auto& a = b.pads[net.pads[0]];
        const auto& z = b.pads[net.pads[1]];
        result.candidate = {layer, net.width, {a.pos, z.pos}};
        const auto margins = detail::with_margin(opt);
        detail::StaticChecker checker(b, margins);
        std::vector<detail::ClearanceHit> hits;
        std::vector<Violation> violations;
        checker.check(target, layer, false, Shape::capsule(a.pos, z.pos, net.width / 2), 0, violations, &hits);
        Nets blockers;
        for (const auto& hit : hits) {
            auto& h = result.hits.emplace_back(identify(b, hit, layer));
            if (h.object == "track" || h.object == "via") blockers.insert(hit.item->net);
        }
        if (!common) {
            auto& h = result.hits.emplace_back();
            h.object = "pad layer";
            h.rule = "no common copper layer";
            h.index = net.pads[1];
            h.layer = b.layers[layer].name;
            h.net = net.name;
        }
        if (violations.size() > hits.size()) {
            // The static checker emits policy failures after the outline
            // test and before the spatial query.
            const std::size_t offset = !hits.empty() && !hits.front().item ? 1 : 0;
            for (std::size_t i = 0; i < violations.size() - hits.size(); ++i) {
                auto& h = result.hits.emplace_back();
                h.object = "policy";
                h.rule = violations[offset + i].what;
                h.layer = b.layers[layer].name;
            }
        }
        Board control = b;
        if (replay(control, target, result.candidate, opt)) return {};
        for (auto& h : result.hits) {
            if (stop()) return {};
            Board copy = b;
            h.necessary = lift(copy, h, layer) && replay(copy, target, result.candidate, opt);
            if (!h.necessary || !result.selected.via) continue;
            if (h.object == "pad layer") result.via = ViaNeed::ForcedByPads;
            else if (movable(model, b.net_index(h.net)) && (h.object == "track" || h.object == "via"))
                result.via = ViaNeed::MovableBlocker;
            else result.via = ViaNeed::FixedOnSpan;
        }
        if (common) probe_rules(layer);
        return blockers;
    }

    // Convert only the replacement paths. Keep the original bytes of all other objects.
    std::string image(const Nets& nets, const RouteResult& r) const {
        const auto& pcb = model.pcb;
        const auto layers = pcb.copper_layer_names();
        const auto& b = model.board;
        KiCadEditSet edits;
        auto down = [](Vec2 p) { return Vec2{p.x, -p.y}; };
        for (int n : nets) {
            const auto& name = b.nets[n].name;
            for (auto* s : pcb.segments_on_net(name)) edits.remove_top_level_indices.push_back(s->top_level_index);
            for (auto* v : pcb.vias_on_net(name)) edits.remove_top_level_indices.push_back(v->top_level_index);
            for (const auto& w : r.nets[n].wires) {
                auto& s = edits.add_segments.emplace_back();
                s.net_name = name;
                s.layer = layers.at(w.layer);
                s.width_um = w.width;
                s.start_um = down(w.pts.front());
                s.end_um = down(w.pts.back());
            }
            for (const auto& via : r.nets[n].vias) {
                auto& v = edits.add_vias.emplace_back();
                v.net_name = name;
                v.position_um = down(via.pos);
                v.size_um = b.vias[via.padstack].diameter;
                v.drill_um = b.vias[via.padstack].drill;
                v.start_layer = layers.front();
                v.end_layer = layers.back();
            }
        }
        return pcb.write_with_edits(edits);
    }

    bool check(const Nets& nets, const Board& bare, const RouteResult& r) {
        if (!verify_routes(bare, r, opt).empty()) return false;
        for (int n : nets)
            if (!copper_connected(bare, r, n, true)) return false;
        const auto text = image(nets, r);
        const auto project = source.project.value_or(""), dru = source.rules.value_or("");
        const auto written = native_board_snapshot(text, project, dru);
        const auto& b = written.board;
        const auto empty = empty_route(b);
        Nets after;
        for (int n : nets) after.insert(b.net_index(model.board.nets[n].name));
        if (after.contains(-1) || after.size() != nets.size()) return false;
        // Check the rounded coordinates again with the same margins.
        Board original_rules = b;
        remove_nets(original_rules, after);
        auto rounded = empty;
        for (const auto& w : b.fixed_wires)
            if (after.contains(w.net)) rounded.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
        for (const auto& v : b.fixed_vias)
            if (after.contains(v.net)) rounded.nets[v.net].vias.push_back({v.padstack, v.pos});
        if (!verify_routes(original_rules, rounded, written.options()).empty()) return false;
        for (int n = 0; n < int(b.nets.size()); ++n)
            if (!copper_connected(b, empty, n, true)) {
                result.reason = "A net has an open connection after readback.";
                return false;
            }
        const double value = cost(b, after);
        if (!(value < result.before_um - 1e-6)) {
            result.reason = "The total cost did not decrease.";
            return false;
        }
        if (stop()) return false;
        NativePlanInputs inputs{model.pcb, model.rules, {}, project, dru};
        if (!clean_swap_drc(inputs, text, opt.cancel)) {
            result.reason = "KiCad did not confirm zero violations and zero open connections.";
            return false;
        }
        if (stop()) return false;
        result.replacement = text;
        result.after_um = value;
        result.reason = "KiCad confirmed zero violations and zero open connections.";
        if (result.selected.via) result.via = ViaNeed::Removable;
        return true;
    }

    void run() {
        const auto& b = model.board;
        if (!movable(model, target)) {
            result.reason = "Select an unlocked, connected two-pad net with simple copper.";
            return;
        }
        // The selected piece must carry the connection between the two pads.
        auto cut = empty_route(b);
        auto& removed = result.selected.via ? cut.fixed_via_removed : cut.fixed_wire_removed;
        removed.resize(result.selected.index + 1);
        removed.back() = 1;
        if (copper_connected(b, cut, target, true)) {
            result.reason = "The selected piece is outside the two-pad path or has a parallel path.";
            return;
        }
        const auto& net = b.nets[target];
        result.net = net.name;
        const auto& a = b.pads[net.pads[0]];
        const auto& z = b.pads[net.pads[1]];
        int layer = -1;
        bool common = false;
        for (int i = 0; i < int(b.layers.size()); ++i) {
            if (!a.on_layer(i)) continue;
            if (b.layers[i].power) {
                if (z.on_layer(i)) common = true;
                continue;
            }
            if (layer < 0) layer = i;
            if (z.on_layer(i)) {
                common = true;
                layer = i;
                if (result.selected.via || b.fixed_wires[result.selected.index].layer == i) break;
            }
        }
        if (layer < 0 || (common && !z.on_layer(layer)) || norm(a.pos - z.pos) == 0 ||
            (!result.selected.via && norm(a.pos - z.pos) >= cost(b, {target}) - 1e-6)) {
            result.reason = "No shorter direct span is available.";
            return;
        }
        result.status = SpanStatus::Witness;
        result.reason = "The direct path has no verified swap.";
        auto blockers = inspect(layer, common);
        if (stop() || !common) return;
        if (blockers.size() > 3) {
            result.reason = "More than three nets cross the span.";
            return;
        }
        for (int n : blockers)
            if (!movable(model, n)) return;
        Nets nets = blockers;
        nets.insert(target);
        result.before_um = cost(b, nets);

        // Start again from the source. No lifted object or rule enters this trial.
        Board bare = b;
        remove_nets(bare, nets);
        auto direct = bare;
        if (!replay(direct, target, result.candidate, opt)) return;
        std::vector<int> order(blockers.begin(), blockers.end());
        do {
            if (stop()) return;
            auto route = empty_route(bare);
            Board work = bare;
            const auto& w = result.candidate;
            route.nets[target].wires.push_back(w);
            work.fixed_wires.push_back({target, w.layer, w.width, w.pts});
            result.order = {net.name};
            bool complete = true;
            for (int n : order) {
                result.order.push_back(b.nets[n].name);
                auto path = diagnostic_path(work, opt, n, result.expansions, result.limit);
                if (stop()) return;
                if (!path) {
                    if (result.expansions >= result.limit) {
                        result.status = SpanStatus::SearchLimitReached;
                        result.reason = "The A* expansion limit stopped the search.";
                        return;
                    }
                    complete = false;
                    break;
                }
                for (const auto& wire : path->wires) work.fixed_wires.push_back({n, wire.layer, wire.width, wire.pts});
                for (const auto& v : path->vias) work.fixed_vias.push_back({n, v.padstack, v.pos});
                route.nets[n].wires = std::move(path->wires);
                route.nets[n].vias = std::move(path->vias);
            }
            if (complete && check(nets, bare, route)) return;
        } while (std::next_permutation(order.begin(), order.end()));
    }
};

}  // namespace

SpanWitness explain_span(const GuiDesign& source, SpanSelection selected, int limit,
                         const std::function<bool()>& cancel, int threads) {
    SpanWitness result;
    result.selected = selected;
    result.source_sha256 = input_sha256(source.board);
    result.project_sha256 = input_sha256(source.project.value_or(""));
    result.rules_sha256 = input_sha256(source.rules.value_or(""));
    result.limit = std::max(0, limit);
    bool cancelled = false;
    try {
        auto m = native_board_snapshot(source.board, source.project.value_or(""), source.rules.value_or(""));
        auto opt = m.options();
        opt.threads = threads;
        opt.cancel = [&] { return cancelled = cancelled || (cancel && cancel()); };
        const auto& name = selected.via ? m.pcb.vias.at(selected.index).net_name
                                        : m.pcb.segments.at(selected.index).net_name;
        const int target = m.board.net_index(name);
        Trial trial{source, m, opt, result, target};
        trial.run();
    } catch (const std::exception& e) {
        result.status = SpanStatus::Inconclusive;
        result.reason = e.what();
        result.replacement.reset();
    }
    if (cancelled) {
        result.status = SpanStatus::Cancelled;
        result.reason = "Cancelled.";
        result.replacement.reset();
    }
    return result;
}

bool replay_span(const GuiDesign& source, const SpanWitness& w) {
    if ((w.status != SpanStatus::Witness && w.status != SpanStatus::SearchLimitReached) ||
        input_sha256(source.board) != w.source_sha256 || input_sha256(source.project.value_or("")) != w.project_sha256 ||
        input_sha256(source.rules.value_or("")) != w.rules_sha256) return false;
    const auto fresh = explain_span(source, w.selected, w.limit);
    return fresh.status == w.status && fresh.via == w.via && fresh.net == w.net && fresh.reason == w.reason &&
           fresh.expansions == w.expansions && fresh.hits == w.hits && fresh.order == w.order &&
           fresh.before_um == w.before_um && fresh.after_um == w.after_um && fresh.replacement == w.replacement &&
           fresh.candidate.layer == w.candidate.layer && fresh.candidate.width == w.candidate.width &&
           std::ranges::equal(fresh.candidate.pts, w.candidate.pts, [](Vec2 a, Vec2 z) {
               return a.x == z.x && a.y == z.y;
           });
}

std::string SpanWitness::summary() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    constexpr const char* states[]{"Witness", "Inconclusive", "SearchLimitReached", "Cancelled"};
    constexpr const char* needs[]{"", "Forced by pad layers.", "Fixed obstacle on this span.",
                                  "A movable net blocks this span.", "Removable via."};
    out << states[int(status)] << " " << net << " " << needs[int(via)] << " " << reason
        << " " << expansions << " of " << limit << " A* expansions.";
    if (candidate.pts.size() == 2) {
        const auto a = candidate.pts.front(), z = candidate.pts.back();
        out << "\nDirect span in mm (PCB)  (" << a.x / 1000 << ", " << -a.y / 1000
            << ") to (" << z.x / 1000 << ", " << -z.y / 1000 << "), width " << candidate.width << " um.";
    }
    for (const auto& h : hits) {
        out << "\n" << (h.necessary ? "Single lift passed" : "Intersection only") << "  " << h.object
            << " " << h.index << " " << h.net << (h.locked ? " (locked)" : "") << " " << h.layer << " " << h.rule;
        if (h.required_um > 0 || h.shortfall_um > 0)
            out << "  gap " << h.distance_um << " um, required " << h.required_um << " um, short by " << h.shortfall_um << " um";
    }
    if (replacement) out << "\nLength plus 2000 um per via fell from " << before_um << " to " << after_um << " um.";
    return out.str();
}

}  // namespace kr
