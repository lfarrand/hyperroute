// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ai_board_optimizer.hpp"

#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/ai_routability.hpp"
#include "kr/ai_tool_orchestrator.hpp"
#include "kr/emc_audit.hpp"
#include "kr/input_sha256.hpp"
#include "kr/native_board_model.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/version.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <future>
#include <limits>
#include <queue>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr::pareto {
namespace {
using std::string;
using enum Goal;

struct Focus {
    string chip, cap, hot, open;
    Vec2 away{};
};

// Read the same 8 by 8 tiles as the pre-route model. Keep the first pad on a tie.
Focus select(const NativeBoardModel& m, const routability::Forecast& forecast,
             const Optimization& o, const GhostModels& loads) {
    Focus f;
    const auto& b = m.board;
    const auto box = b.outline_bbox();
    double peak = -1;
    std::set<string> routed;
    for (const auto& s : m.pcb.segments) routed.insert(s.net_name);
    for (const auto& a : m.pcb.arcs) routed.insert(a.net_name);
    for (const auto& v : m.pcb.vias) routed.insert(v.net_name);
    for (const auto& n : b.nets) {
        if (o.limits.goal != CloseRemainingOpens) break;
        if (n.pads.size() != 2 || routed.contains(n.name)) continue;
        for (int i : n.pads) {
            const auto& pad = b.pads.at(i);
            const auto* fp = m.pcb.find_footprint(pad.ref);
            if (!fp || fp->locked || !pad.ref.starts_with("U")) continue;
            constexpr int side = routability::side;
            auto bin = [](double v) { return static_cast<int>(std::clamp(v * side, 0., side - 1.)); };
            const int x = bin((pad.pos.x - box.x0) / (box.x1 - box.x0));
            const int y = bin((pad.pos.y - box.y0) / (box.y1 - box.y0));
            for (int l = 0; l < static_cast<int>(b.layers.size()); ++l) {
                if (!pad.on_layer(l)) continue;
                const double demand = forecast.congestion.at((l * side + y) * side + x);
                if (demand > peak) {
                    peak = demand;
                    f.open = n.name;
                    f.chip = pad.ref;
                }
            }
        }
    }
    double watts = 0;
    Vec2 centre{};
    double sum = 0;
    for (const auto& [ref, w] : loads.watts) {
        const auto* fp = m.pcb.find_footprint(ref);
        if (!fp || !std::isfinite(w) || w < 0) throw std::invalid_argument("Check each thermal load.");
        centre = centre + fp->position_um * w;
        sum += w;
        if (w > watts && !fp->locked) {
            f.hot = ref;
            watts = w;
        }
    }
    if (!std::isfinite(centre.x + centre.y + sum)) throw std::invalid_argument("Invalid heat total.");
    if (watts > 0) {
        auto d = m.pcb.find_footprint(f.hot)->position_um - centre * (1 / sum);
        f.away = norm(d) > 1 ? d * (1 / norm(d)) : Vec2{1, 0};
    }
    if (o.limits.goal == OptimizePowerAndEmc) {
        // A bypass capacitor must share both the supply and the return with a package.
        std::set<string> grounded;
        for (const auto& p : b.pads)
            if (p.net >= 0 && b.nets.at(p.net).name == o.ground) grounded.insert(p.ref);
        double best = std::numeric_limits<double>::infinity();
        for (const auto& net : b.nets) {
            if (net.name != o.supply) continue;
            for (int i : net.pads) {
                const auto& c = b.pads.at(i);
                if (!c.ref.starts_with("C") || !grounded.contains(c.ref)) continue;
                const auto* fp = m.pcb.find_footprint(c.ref);
                if (!fp || fp->locked || fp->dnp) continue;
                for (int j : net.pads) {
                    const auto& u = b.pads.at(j);
                    if (!u.ref.starts_with("U") || !grounded.contains(u.ref)) continue;
                    const double distance = norm(c.pos - u.pos);
                    if (distance >= best) continue;
                    best = distance;
                    f.cap = c.ref;
                    f.chip = u.ref;
                }
            }
        }
    }
    return f;
}

double bypass(const NativeBoardModel& m, const Focus& focus, const Optimization& o) {
    if (focus.cap.empty()) return 0;
    double mm = 0;
    for (const auto& net : m.board.nets) {
        if (net.name != o.supply && net.name != o.ground) continue;
        auto pin = [&](const string& ref) {
            auto it = std::ranges::find_if(net.pads, [&](int i) { return m.board.pads.at(i).ref == ref; });
            if (it == net.pads.end()) throw std::invalid_argument("Missing bypass pad.");
            return static_cast<std::size_t>(*it);
        };
        auto answer = ai::EngineeringToolOrchestrator::measure_distance(m.board, {{pin(focus.chip), pin(focus.cap)}});
        if (answer.abstained) throw std::invalid_argument(answer.explanation);
        mm += answer.evidence.at(0).facts.numbers.at("euclidean").value;
    }
    return mm;
}

Score score(const NativeBoardModel& m, const Focus& f, const Optimization& o,
            const std::map<string, double>& readings, int drc) {
    Score s;
    s.drc_violations = drc;
    s.unrouted_opens = static_cast<int>(readings.at("unrouted"));
    s.max_temp_c = readings.at("peak_c");
    for (const auto& [name, value] : readings)
        if (name.ends_with("/coupling") || name.ends_with("/reflection")) s.si_peak = std::max(s.si_peak, value);
    auto report = audit_emc(m.pcb, &m.rules);
    s.unassessed_emc = report.unassessed_count;
    for (const auto& finding : report.findings) s.emc_risk_score += finding.risk_score;
    s.bypass_mm = bypass(m, f, o);
    s.via_count = static_cast<int>(m.pcb.vias.size());
    s.est_cost_usd = o.via_usd * s.via_count;
    auto copper = [&](const auto& spans) {
        for (const auto& span : spans) {
            s.wirelength_mm += span.length_um() / 1000;
            s.est_cost_usd += o.copper_usd_per_mm2 * span.length_um() * span.width_um / 1e6;
            if (!o.supply.empty() && span.net_name == o.supply) s.power_squares += span.length_um() / span.width_um;
        }
    };
    copper(m.pcb.segments);
    copper(m.pcb.arcs);
    if (!std::isfinite(s.est_cost_usd + s.power_squares + s.emc_risk_score + s.bypass_mm))
        throw std::invalid_argument("Invalid copper or cost data.");
    return s;
}

// Fix every other part. Give the Fast Placement legalizer a target in its Y-up frame.
string move_part(const NativeBoardModel& m, const string& ref, Vec2 shift, bool rotate) {
    const auto source = extract_placement_board(m.pcb);
    auto staged = build_placer_board_from_placement(source, m.pcb, &m.rules);
    for (auto& p : staged.parts) p.locked = p.locked || p.ref != ref;
    auto trial = staged;
    auto target = std::ranges::find(trial.parts, ref, &PlacerPart::ref);
    if (target == trial.parts.end() || target->locked) throw std::invalid_argument("No movable target.");
    auto& part = *target;
    part.pos_um = part.pos_um + Vec2{shift.x, -shift.y};
    if (rotate) part.angle_deg = std::fmod(part.angle_deg + 90, 360.);
    std::vector<string> unplaced;
    string error;
    if (!legalize_placement(trial, {}, interactive_fast_options(), staged, &unplaced, nullptr, &error) ||
        !unplaced.empty()) throw std::invalid_argument("Fast Placement refused the move. " + error);
    const auto edits = extract_placement_moves(source, trial);
    if (edits.size() != 1 || edits[0].ref != ref) throw std::invalid_argument("Check the placement target.");
    auto change = apply_placement_moves_to_pcb_text(m.pcb.raw_text, edits);
    if (!change.ok) throw std::invalid_argument(change.errors.at(0));
    return change.pcb_text;
}

// The graph has at most 16 nodes. Each edge joins two points on one track axis.
// Test the complete revision again on the CPU after the search.
string connect(const NativeBoardModel& m, const Net& net, Budget& budget, unsigned& count) {
    const auto& b = m.board;
    const auto& a = b.pads.at(net.pads.at(0));
    const auto& z = b.pads.at(net.pads.at(1));
    const int layer = a.on_layer(0) && z.on_layer(0) ? 0 : static_cast<int>(b.layers.size()) - 1;
    if (!a.on_layer(layer) || !z.on_layer(layer)) throw std::invalid_argument("No common outer layer.");
    const double pitch = net.width + net.clearance + 500;
    const auto axis = [pitch](double x, double y) {
        return std::set<double>{x, y, std::min(x, y) - pitch, std::max(x, y) + pitch};
    };
    std::vector<Vec2> points;
    for (double x : axis(a.pos.x, z.pos.x))
        for (double y : axis(a.pos.y, z.pos.y)) points.push_back({x, y});
    using Index = std::size_t;
    const auto index = [&](Vec2 p) {
        return static_cast<Index>(std::ranges::find_if(points, [p](Vec2 q) {
            return p.x == q.x && p.y == q.y;
        }) - points.begin());
    };
    const auto start = index(a.pos), end = index(z.pos);
    if (start == end) throw std::invalid_argument("The pads coincide.");
    std::vector<double> cost(points.size(), std::numeric_limits<double>::infinity());
    std::vector<Index> parent(points.size());
    using Node = std::tuple<double, Index, double>;
    std::priority_queue<Node, std::vector<Node>, std::greater<>> queue;
    cost[start] = 0;
    queue.emplace(0, start, 0);
    while (!queue.empty()) {
        const auto [priority, i, g] = queue.top();
        queue.pop();
        if (g != cost[i]) continue;
        if (!budget.expand()) return {};
        ++count;
        if (i == end) {
            KiCadEditSet edits;
            for (auto j = i; j != start; j = parent[j]) {
                auto& s = edits.add_segments.emplace_back();
                s.start_um = {points[j].x, -points[j].y};
                s.end_um = {points[parent[j]].x, -points[parent[j]].y};
                s.width_um = net.width;
                s.layer = layer == 0 ? "F.Cu" : "B.Cu";
                s.net_name = net.name;
            }
            return m.pcb.write_with_edits(edits);
        }
        for (Index j = 0; j < points.size(); ++j) {
            const auto p = points[i], q = points[j];
            if (p.x != q.x && p.y != q.y) continue;
            const double next = g + norm(q - p);
            if (next >= cost[j]) continue;
            const double gap = net.width / 2 + net.clearance + 10;
            if (std::ranges::any_of(b.fixed_wires, [&](const auto& wire) {
                if (wire.layer != layer || wire.net == a.net) return false;
                for (Index k = 1; k < wire.pts.size(); ++k)
                    if (dist_segment_segment(p, q, wire.pts[k - 1], wire.pts[k]) < gap + wire.width / 2)
                        return true;
                return false;
            })) continue;
            if (std::ranges::any_of(b.pads, [&](const auto& pad) {
                return pad.net != a.net && std::ranges::any_of(pad.copper, [&](const auto& land) {
                    return (land.layer < 0 || land.layer == layer) && dist_segment_shape(p, q, land.shape) < gap;
                });
            })) continue;
            cost[j] = next;
            parent[j] = i;
            queue.emplace(next + std::abs(q.x - z.pos.x) + std::abs(q.y - z.pos.y), j, next);
        }
    }
    throw std::invalid_argument("No clear path on the local grid.");
}

string widen(const KiCadPcb& pcb, const KiCadSegment& span, unsigned path) {
    const auto* width = pcb.root.items.at(span.top_level_index).find("width");
    if (!width || width->size() != 2) throw std::invalid_argument("Missing track width.");
    const auto& value = width->items[1];
    const double mm = (span.width_um + (path + 1) * 50) / 1000;
    char text[64];
    auto end = std::to_chars(text, text + sizeof(text), mm, std::chars_format::fixed, 6);
    if (end.ec != std::errc{}) throw std::invalid_argument("Invalid track width.");
    return string(pcb.raw_text).replace(value.byte_start, value.byte_end - value.byte_start, text, end.ptr - text);
}

// A through via needs a return conductor on a second layer.
bool landing(const KiCadPcb& pcb, const KiCadSegment& span, Vec2 point) {
    for (const auto& s : pcb.segments)
        if (s.net_name == span.net_name && s.layer != span.layer &&
            dist_point_segment(point, s.start_um, s.end_um) <= s.width_um / 2) return true;
    for (const auto& zone : pcb.zones)
        if (!zone.is_keepout && zone.net_name == span.net_name)
            for (const auto& fill : zone.filled_polygons)
                if (!fill.is_island && fill.layer != span.layer && point_in_polygon(point, fill.pts_um)) return true;
    return false;
}

string stitch(const NativeBoardModel& m, const KiCadSegment& span, Vec2 point) {
    const auto found = std::ranges::find(m.board.nets, span.net_name, &Net::name);
    if (found == m.board.nets.end()) throw std::invalid_argument("Missing return net.");
    const auto& net = *found;
    const auto& pad = m.board.vias.at(net.via);
    KiCadEditSet edits;
    auto& via = edits.add_vias.emplace_back();
    via.net_name = net.name;
    via.net_id = span.net_id;
    via.position_um = point;
    via.size_um = pad.diameter;
    via.drill_um = pad.drill;
    via.start_layer = "F.Cu";
    via.end_layer = "B.Cu";
    return m.pcb.write_with_edits(edits);
}

struct Trial {
    Trajectory candidate;
    unsigned expansions = 0;
    bool exhausted = false, drc = false;
    string refusal;
};

unsigned share(unsigned total, unsigned path) {
    return total / 5 + (path < total % 5 ? 1u : 0u);
}

NativeBoardModel native(const string& data, const GhostProject& p) {
    return make_native_board_for_routing(read_kicad_input(data, "copy.kicad_pcb"),
                                        parse_kicad_project_rules(p.project_json), p.custom_rules);
}

void run(Trial& trial, unsigned path, const GhostDesign& base, const GhostProject& project,
         const Optimization& o, const NativeBoardModel& initial, const Focus& f) {
    auto& c = trial.candidate;
    c.path = path;
    c.edit = {GhostDomain::Copper, base.sha256(), base.pcb};
    const auto goal = o.limits.goal;
    const auto turn = optimization_turn(base, o);
    const auto cap = share(o.limits.max_steps, path);
    const unsigned nodes = share(o.limits.max_expansions, path);
    Budget budget(nodes);
    ai_provenance::ReviewLedger ledger;
    // Each step starts with the last verified copy. Check against the original
    // to detect a broken connection even if another path closed an open.
    std::optional<NativeBoardModel> copy;
    const NativeBoardModel* current = &initial;
    using replay::Kind;
    std::shared_ptr<replay::NativeTimeline> timeline;
    auto step = [&](Kind kind, string label, auto propose) {
        if (c.steps.size() == cap) {
            trial.exhausted = true;
            return false;
        }
        c.steps.push_back(std::move(label));
        c.edit.replacement = propose();
        if (c.edit.replacement.empty()) {
            trial.exhausted = true;
            return false;
        }
        if (c.edit.replacement == current->pcb.raw_text) {
            trial.refusal = "The step did not change the board.";
            return false;
        }
        auto review = ai_autofix_studio::AutoFix::preview_edit(base, c.edit, project, turn, ledger);
        const auto& d = review.delta();
        if (!review.can_accept() || d.drc_after != 0) {
            trial.drc = d.drc_after != 0;
            trial.refusal = review.refusal().empty() ? "DRC violation." : review.refusal();
            return false;
        }
        if (!timeline)
            timeline = std::make_shared<replay::NativeTimeline>(base.pcb, project.project_json, project.custom_rules);
        const auto reason = goal == CloseRemainingOpens ? " to close the open net." :
                            goal == ReduceThermalHotspots ? " to reduce the peak temperature." :
                            " to improve the supply and return paths.";
        if (!timeline->record(kind, c.steps.back() + reason, c.edit.replacement)) {
            trial.refusal = timeline->conflicts().front().reason;
            return false;
        }
        c.replay = timeline;
        c.evidence = d;
        copy.emplace(native(c.edit.replacement, project));
        current = &*copy;
        return true;
    };
    if (goal == CloseRemainingOpens) {
        if (f.open.empty()) throw std::invalid_argument("No open two-pad net on a movable IC.");
        constexpr std::array<Vec2, 5> shifts{{{1500, 0}, {0, 1500}, {-1500, 0}, {0, -1500}, {3000, 0}}};
        c.edit.domain = GhostDomain::Placement;
        if (!step(Kind::PlacementBlock, "Move " + f.chip, [&] { return move_part(initial, f.chip, shifts[path], path == 4); })) return;
        if (!step(Kind::CriticalBusRoute, "Route " + f.open, [&] {
            const auto found = std::ranges::find(current->board.nets, f.open, &Net::name);
            if (found == current->board.nets.end()) throw std::invalid_argument("Missing open net.");
            const auto& net = *found;
            return connect(*current, net, budget, trial.expansions);
        })) return;
    } else {
        if (goal == ReduceThermalHotspots && !f.hot.empty()) {
            c.edit.domain = GhostDomain::Placement;
            if (!step(Kind::PlacementBlock, "Spread " + f.hot, [&] {
                return move_part(initial, f.hot, f.away * (1500. * (path + 1)), false);
            })) return;
        }
        if (goal == OptimizePowerAndEmc && !f.cap.empty()) {
            c.edit.domain = GhostDomain::Placement;
            const auto target = initial.pcb.find_footprint(f.chip)->position_um;
            const auto offset = target - initial.pcb.find_footprint(f.cap)->position_um;
            if (!step(Kind::DecouplingMove, "Move " + f.cap + " toward " + f.chip, [&] {
                return move_part(initial, f.cap, offset * ((path + 1.) / 7), false);
            })) return;
        }
        // Prefer copper near the part. Use file order for equal distances.
        const auto* part = current->pcb.find_footprint(goal == ReduceThermalHotspots ? f.hot : f.cap);
        const auto target = part ? part->position_um : Vec2{};
        auto nearest = [&](bool via) {
            const KiCadSegment* best = nullptr;
            double distance = std::numeric_limits<double>::infinity();
            for (const auto& span : current->pcb.segments) {
                if (span.locked || span.net_name != (via ? o.ground : o.supply)) continue;
                const auto point = span.start_um + (span.end_um - span.start_um) * ((path + 1.) / 6);
                const auto gap = via ? norm(point - target) : dist_point_segment(target, span.start_um, span.end_um);
                if (gap >= distance || (via && (span.length_um() < 1500 || !landing(current->pcb, span, point)))) continue;
                distance = gap;
                best = &span;
            }
            return best;
        };
        if (const auto* span = nearest(false))
            if (!step(Kind::CriticalBusRoute, "Widen " + o.supply, [&] { return widen(current->pcb, *span, path); })) return;
        if (path % 2 == 0 || c.steps.size() < 2) {
            if (const auto* span = nearest(true)) {
                const auto point = span->start_um + (span->end_um - span->start_um) * ((path + 1.) / 6);
                if (!step(Kind::CriticalBusRoute, goal == ReduceThermalHotspots ? "Add thermal via" : "Add return via",
                          [&] { return stitch(*current, *span, point); })) return;
            }
        }
    }
    if (c.steps.size() < 2) {
        trial.refusal = "No complete two-step plan for this goal.";
        return;
    }
    const auto& d = c.evidence;
    c.baseline = score(initial, f, o, d.before, d.drc_before);
    c.result = score(*current, f, o, d.after, d.drc_after);
    c.delta = c.result - c.baseline;
    if (c.delta.unrouted_opens > 0 || (goal == CloseRemainingOpens && c.delta.unrouted_opens >= 0) ||
        (goal == ReduceThermalHotspots && c.delta.max_temp_c >= 0) ||
        (goal == OptimizePowerAndEmc && (c.delta.bypass_mm > 0 || c.delta.emc_risk_score > 0 ||
         (c.delta.power_squares >= 0 && c.delta.emc_risk_score >= 0 && c.delta.bypass_mm >= 0))))
        trial.refusal = "The CPU found no improvement for this goal.";
}
} // namespace

ai_provenance::ReviewTurn optimization_turn(const GhostDesign& design, const Optimization& o) {
    ai_provenance::ReviewTurn turn;
    turn.runtime.board_sha256 = input_sha256(design.pcb);
    turn.runtime.model_pack_id = o.weights.empty() ? "native-editor" : "routability";
    turn.runtime.model_pack_sha256 = o.weights.empty() ? input_sha256(string("native-editor") + KR_BUILD_COMMIT)
                                                     : input_sha256(o.weights);
    turn.prompt_sha256 = input_sha256("Optimize My Board/" + std::to_string(static_cast<int>(o.limits.goal)) +
                                      input_sha256(o.supply) + input_sha256(o.ground));
    return turn;
}

Comparison optimize(const GhostDesign& live, const GhostProject& p, const Optimization& o) {
    const GhostDesign base = live;
    if ((o.limits.goal != OptimizePowerAndEmc && o.limits.goal != CloseRemainingOpens &&
         o.limits.goal != ReduceThermalHotspots) ||
        (o.limits.goal != CloseRemainingOpens && (o.supply.empty() || o.ground.empty() || o.supply == o.ground)) ||
        !p.models || o.threads == 0 || o.via_usd < 0 || o.copper_usd_per_mm2 < 0 ||
        !std::isfinite(o.via_usd + o.copper_usd_per_mm2))
        throw std::invalid_argument("Check the goal, net names, solver inputs and nonnegative rates.");
    Comparison out;
    out.before_sha256 = base.sha256();
    auto initial = native(base.pcb, p);
    std::set<string> refs;
    for (const auto& fp : initial.pcb.footprints)
        if (fp.reference.empty() || !refs.insert(fp.reference).second)
            throw std::invalid_argument("Supply a unique reference for each footprint.");
    auto forecast = routability::predict(initial.board, o.limits.max_expansions, o.weights, o.approved_sha256);
    if (!o.weights.empty() && forecast.status == routability::Status::UnknownModel)
        throw std::invalid_argument("Check the model, approved SHA-256 and expansion limit.");
    out.learned_map = forecast.learned_map;
    const auto loads = p.models(base);
    if (loads.design_sha256 != base.sha256()) throw std::invalid_argument("Stale solver inputs.");
    const auto focus = select(initial, forecast, o, loads);
    std::array<Trial, 5> trials;
    unsigned workers = std::min(5u, o.threads);
    auto work = [&](unsigned first) {
        for (unsigned i = first; i < trials.size(); i += workers) {
            try {
                run(trials[i], i, base, p, o, initial, focus);
            } catch (const std::exception& e) {
                trials[i].refusal = string("The CPU stopped this path. ") + e.what();
            }
        }
    };
    std::vector<std::future<void>> tasks;
    for (unsigned i = 1; i < workers; ++i) tasks.push_back(std::async(std::launch::async, work, i));
    work(0);
    for (auto& task : tasks) task.get();
    out.after_sha256 = live.sha256();
    if (out.before_sha256 != out.after_sha256) throw std::runtime_error("The live design changed.");
    for (auto& t : trials) {
        auto& c = t.candidate;
        out.steps += static_cast<unsigned>(c.steps.size());
        out.expansions += t.expansions;
        if (t.exhausted) {
            ++out.exhausted;
            continue;
        }
        if (!t.refusal.empty()) {
            if (t.drc) ++out.pruned_drc;
            out.refusals.push_back(t.refusal);
            continue;
        }
        ++out.verified;
        if (std::ranges::any_of(out.front, [&](const auto& a) {
                return a.edit.replacement == c.edit.replacement || dominates(a.result, c.result);
            })) continue;
        std::erase_if(out.front, [&](const auto& a) { return dominates(c.result, a.result); });
        out.front.push_back(std::move(c));
    }
    return out;
}
} // namespace kr::pareto
