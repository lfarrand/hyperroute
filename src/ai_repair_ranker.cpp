// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_repair_ranker.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>

#include "kr/cross_format.hpp"

namespace kr::ai_repair {

std::vector<Pass> history(const grid_router::ConflictReplay& replay, int decision_pass) {
    std::vector<Pass> result;
    for (int n = 1; n < decision_pass && n <= grid_router::ConflictReplay::max_passes; ++n) {
        if (!replay.complete(n)) continue;
        const auto cells = replay.cells(n);
        result.push_back({n, true, {cells.begin(), cells.end()}});
    }
    return result;
}

namespace {

void rank(Report& out, const std::vector<Action>& actions, const std::vector<Pass>& past,
          const Options& opt) {
    // At most one observation per region and pass. A via and a track can
    // share a cell. Their competitors can be the same nets.
    std::map<Region, Features> regions;
    std::set<int> seen;
    bool valid = true;
    for (const auto& pass : past) {
        if (!pass.complete || pass.number >= opt.decision_pass) continue;
        if (pass.number <= 0 || !seen.insert(pass.number).second ||
            pass.number > grid_router::ConflictReplay::max_passes) {
            valid = false;
            continue;
        }
        ++out.passes;
        std::map<Region, std::pair<int, bool>> cells;
        for (const auto& c : pass.cells) {
            if (c.competitors <= 0) {
                valid = false;
                continue;
            }
            auto& cell = cells[{c.layer, c.x, c.y, c.net}];
            cell.first = std::max(cell.first, c.competitors);
            cell.second |= c.via;
        }
        for (const auto& [key, cell] : cells) {
            auto& f = regions[key];
            ++f.passes;
            f.competitors = std::max(f.competitors, cell.first);
            if (cell.second) ++f.via_passes;
        }
    }
    for (const auto& a : actions) {
        Features f = regions[a.region];
        f.move = a.move;
        f.refill = std::holds_alternative<Refill>(a.proposal);
        out.queue.push_back({out.queue.size(), std::move(f), std::nullopt});
    }
    if (!valid || opt.policy == Policy::Fixed || opt.training.empty()) return;

    // Tabular imitation estimates the fraction of verified successes.
    // For a terminal action Q is its mean return. Use cleared faults per
    // expansion as the return. Integer division keeps ties reproducible.
    constexpr long long scale = 1000000;
    struct Sample { long long sum = 0, count = 0; };
    std::map<Features, Sample> model;
    for (const auto& row : opt.training) {
        if (!row.verified || !row.terminal || row.expansions <= 0 || row.faults_cleared < 0) return;
        auto& sample = model[row.state_action];
        const long long reward = opt.policy == Policy::Imitation
            ? (row.faults_cleared > 0 ? scale : 0)
            : scale * row.faults_cleared / row.expansions;
        if (sample.sum > std::numeric_limits<long long>::max() - reward) return;
        sample.sum += reward;
        ++sample.count;
    }
    // Do not infer a quiet region from a missing pass history. A refill
    // action can also have direct evidence from a DRC finding.
    std::set<Features> covered;
    for (const auto& item : out.queue) {
        const auto& f = item.features;
        if (f.move.empty() || (!f.refill && out.passes == 0) || !model.contains(f)) return;
        if (opt.policy == Policy::OfflineRL && !covered.insert(f).second) return;
    }
    for (auto& item : out.queue) {
        const auto& sample = model.at(item.features);
        item.score = sample.sum / sample.count;
    }
    std::stable_sort(out.queue.begin(), out.queue.end(),
                     [](const Ranked& a, const Ranked& b) { return a.score > b.score; });
}

bool usable(const Evidence& e, const Options& opt) {
    return !opt.rules_revision.empty() && e.rules_revision == opt.rules_revision &&
           e.refilled_and_reloaded && e.applicable_checks_passed && e.locks_preserved;
}

bool movable(const Board& board, const RouterOptions& opt, int net) {
    if (net < 0 || static_cast<std::size_t>(net) >= board.nets.size()) return false;
    const auto& name = board.nets[net].name;
    return std::find(opt.protected_nets.begin(), opt.protected_nets.end(), name) == opt.protected_nets.end();
}

bool finite_point(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::abs(p.x) <= kMaxLengthUm &&
           std::abs(p.y) <= kMaxLengthUm;
}

bool same_copper(const NetRoute& a, const NetRoute& b) {
    const auto equal = [](Vec2 p, Vec2 q) { return p.x == q.x && p.y == q.y; };
    if (a.wires.size() != b.wires.size() || a.vias.size() != b.vias.size()) return false;
    for (std::size_t i = 0; i < a.wires.size(); ++i) {
        const auto& w = a.wires[i];
        const auto& v = b.wires[i];
        if (w.layer != v.layer || w.width != v.width ||
            !std::equal(w.pts.begin(), w.pts.end(), v.pts.begin(), v.pts.end(), equal)) return false;
    }
    for (std::size_t i = 0; i < a.vias.size(); ++i)
        if (a.vias[i].padstack != b.vias[i].padstack || !equal(a.vias[i].pos, b.vias[i].pos)) return false;
    return true;
}

std::string evaluate(Board board, RouteResult trial, const RouterOptions& router,
                     const Action& action, const ConflictZone& zone, const Evidence& before,
                     const Options& opt, const Checker& check, Report& out) {
    bool target = false;
    for (const auto& n : zone.nets) {
        if (!movable(board, router, n.net_id)) return "Protected or unknown net";
        if (n.net_id == action.region.net) target = true;
        if (n.candidates.size() != 1 ||
            (n.required_connections != -1 && n.required_connections != trial.nets[n.net_id].connections))
            return "Expected one choice with the board connection count";
        const auto& c = n.candidates.front();
        for (const auto& w : c.wires)
            if (w.pts.size() < 2 || !std::all_of(w.pts.begin(), w.pts.end(), finite_point))
                return "Invalid wire";
        for (const auto& v : c.vias)
            if (!finite_point(v.pos) || v.padstack < 0 ||
                static_cast<std::size_t>(v.padstack) >= board.vias.size()) return "Invalid via";
    }
    if (!target) return "The repair omits the target net";
    ConflictSatOptions limits;
    limits.optimize_objective = false;
    limits.max_decisions = 1;  // Each net already has exactly one choice.
    ConflictSatResult choice;
    try {
        choice = solve_conflict_zone(board, router, zone, limits);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    if (choice.status != ConflictSatStatus::Sat) return "The conflict solver refused the choice";
    const NetRoute old_target = trial.nets[action.region.net];
    const auto certification = certify_and_apply_conflict_solution(board, router, zone, choice, trial, false);
    if (!certification.committed) return certification.reject_reason;
    if (same_copper(old_target, trial.nets[action.region.net])) return "No change to the target";
    if (!verify_routes(board, trial, router).empty()) return "Clearance failure";
    // Check every changed net. All other nets retain their exact copper,
    // pads and fixed objects, including any unrelated partial connections.
    for (const auto& n : zone.nets)
        if (!check_copper_connected(board, trial, n.net_id, true)) return "Open connection";

    const auto after = check(board, trial);
    if (!usable(after, opt)) return "Incomplete or stale trial checks";
    if (after.faults.contains(action.target)) return "The target fault remains";
    if (!std::includes(before.faults.begin(), before.faults.end(), after.faults.begin(), after.faults.end()))
        return "New or moved fault";
    out.cleared = static_cast<int>(before.faults.size() - after.faults.size());
    out.clean_connections = trial.connections_routed;
    out.accepted = std::move(trial);
    return {};
}

// Use the same units and Y axis as the item 548 helper. Do not invent a
// padstack or change a through via into a blind via.
std::optional<CandidateRoute> convert(const Board& board, int net, const refill::Tracks& tracks) {
    CandidateRoute route;
    const auto um = [](refill::Point p) { return Vec2{p.x / 1000.0, p.y / -1000.0}; };
    for (const auto& c : tracks) {
        if (!c.generated || !c.movable || board.nets[net].name != c.net || c.width <= 0) return {};
        const int layer = board.layer_index(c.layer);
        if (layer < 0) return {};
        if (c.drill == 0) {
            route.wires.push_back({layer, c.width / 1000.0, {um(c.a), um(c.b)}});
        } else {
            const int via = board.nets[net].via;
            if (via < 0 || static_cast<std::size_t>(via) >= board.vias.size() || c.a != c.b ||
                layer != 0 || board.layer_index(c.end_layer) != static_cast<int>(board.layers.size()) - 1)
                return {};
            const auto& pad = board.vias[via];
            const auto span = effective_via_span(board, pad);
            if (span.from != 0 || span.to != static_cast<int>(board.layers.size()) - 1 ||
                pad.kind != ViaKind::Through || pad.diameter != c.width / 1000.0 ||
                pad.drill != c.drill / 1000.0) return {};
            route.vias.push_back({via, um(c.a)});
        }
    }
    return route;
}

}  // namespace

Report replay(const Board& board, const RouteResult& route, const RouterOptions& router,
              std::vector<Action> actions, const std::vector<Pass>& past,
              const Options& options, const Checker& check) {
    Report out;
    if (!options.enabled) return out;
    const Options opt = options;
    rank(out, actions, past, opt);
    if (!check || route.nets.size() != board.nets.size() || opt.max_trials <= 0 ||
        opt.max_expansions <= 0 || opt.decision_pass <= 0 ||
        std::any_of(route.nets.begin(), route.nets.end(), [](const NetRoute& n) { return !n.arcs.empty(); })) {
        out.rejections.push_back("Missing checker, invalid limits or unsupported route");
        return out;
    }
    const Board snapshot = board;
    const RouteResult base = route;
    const RouterOptions rules = router;
    const auto before = check(Board(snapshot), RouteResult(base));
    if (!usable(before, opt)) {
        out.rejections.push_back("Incomplete or stale input checks");
        return out;
    }
    out.clean_connections = base.connections_routed;
    for (std::size_t i = 0; i < out.queue.size(); ++i) {
        const int left = opt.max_expansions - out.expansions;
        if (out.trials >= opt.max_trials || left <= 0) break;
        const auto& a = actions[out.queue[i].index];
        const int net = a.region.net;
        if (!movable(snapshot, rules, net) || !before.faults.contains(a.target)) {
            out.rejections.push_back("Protected net or absent target");
            continue;
        }
        auto attempt = [&](const ConflictZone& zone) {
            ++out.trials;
            auto reason = evaluate(snapshot, base, rules, a, zone, before, opt, check, out);
            if (!reason.empty()) out.rejections.push_back(reason);
            return reason;
        };
        if (const auto* reroute = std::get_if<Reroute>(&a.proposal)) {
            if (reroute->expansions <= 0 || reroute->expansions > left) {
                out.rejections.push_back("Invalid or excessive search cost");
                continue;
            }
            out.expansions += reroute->expansions;
            attempt(reroute->zone);
        } else {
            auto refill_move = std::get<Refill>(a.proposal);
            const auto input = convert(snapshot, net, refill_move.tracks);
            NetRoute source;
            if (input) {
                source.wires = input->wires;
                source.vias = input->vias;
            }
            if (!input || !same_copper(base.nets[net], source)) {
                out.rejections.push_back("The refill source differs from the route");
                continue;
            }
            auto& limits = refill_move.limits;
            // Each window expands at least one seed before its callback.
            limits.expansions = std::min({limits.expansions, left, opt.max_trials - out.trials});
            const auto result = refill::repair(refill_move.tracks, refill_move.findings, limits,
                [&](const refill::Tracks& tracks, int) -> refill::Check {
                    auto candidate = convert(snapshot, net, tracks);
                    if (!candidate) {
                        ++out.trials;
                        out.rejections.push_back("Invalid refill copper");
                        return {out.rejections.back(), {}};
                    }
                    ConflictZone zone;
                    zone.nets.push_back({net, {std::move(*candidate)}, -1});
                    return {attempt(zone), {}};
                });
            out.expansions += result.expansions;
            if (!result.accepted && !result.reasons.empty()) out.rejections.push_back(result.reasons.back());
        }
        if (out.accepted) {
            out.first_success_rank = static_cast<int>(i + 1);
            break;
        }
    }
    return out;
}

}  // namespace kr::ai_repair
