// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Early reservation of both paths of a local bypass capacitor. See bypass_reserve.hpp.
#include "kr/bypass_reserve.hpp"

#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <iterator>
#include <locale>
#include <map>
#include <sstream>
#include <utility>

#include "kr/routing_plan.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

std::string loop_label(const DecouplingLoopSpec& loop) {
    return loop.name.empty() ? loop.ic_supply_pin + "->" + loop.cap_supply_pad : loop.name;
}

// The audit measures the first pad that matches. Reserve copper for the same one.
int find_pad(const Board& board, const std::string& spec) {
    for (std::size_t i = 0; i < board.pads.size(); ++i)
        if (board_pad_matches(board.pads[i], spec)) return static_cast<int>(i);
    return -1;
}

bool named(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

// A net that the caller leaves alone must not receive new copper.
std::string closed_net(const Board& board, const RouterOptions& opt, int net) {
    const auto& name = board.nets[static_cast<std::size_t>(net)].name;
    if (named(opt.protected_nets, name)) return "Net " + name + " is protected";
    if (named(opt.skip_nets, name)) return "Net " + name + " is skipped";
    if (named(opt.reroute_nets, name)) return "Net " + name + " is set to reroute";
    if (opt.only_nets.empty() && opt.only_parts.empty()) return {};
    if (named(opt.only_nets, name)) return {};
    for (const auto& pad : board.pads)
        if (pad.net == net && named(opt.only_parts, pad.ref)) return {};
    return "Net " + name + " is not selected";
}

std::string fixed4(double value) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(4) << value;
    return o.str();
}

std::string json_text(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            out += u < 0x10 ? "\\u000" : "\\u001";
            out += "0123456789abcdef"[u & 0xf];
        } else {
            out += c;
        }
    }
    return out + "\"";
}

double measured_mm(const DecouplingLoopResult& loop) {
    return loop.supply_connected && loop.return_connected ? loop.total_loop_mm : 0.0;
}

}  // namespace

const char* bypass_outcome_name(BypassOutcome outcome) {
    switch (outcome) {
        case BypassOutcome::Compliant: return "compliant";
        case BypassOutcome::Kept: return "kept";
        case BypassOutcome::ReserveFailed: return "reserve_failed";
        case BypassOutcome::Rejected: break;
    }
    return "rejected";
}

bool wants_bypass_reserve(const std::vector<DecouplingLoopSpec>& loops) {
    return std::any_of(loops.begin(), loops.end(), [](const auto& loop) { return loop.reserve_before_routing; });
}

std::string format_bypass_trials_json(const std::vector<BypassTrial>& trials) {
    std::string out = "[";
    for (std::size_t i = 0; i < trials.size(); ++i) {
        const auto& t = trials[i];
        out += std::string(i ? ", " : "") + "{\"loop\": " + json_text(t.loop) +
               ", \"outcome\": " + json_text(bypass_outcome_name(t.outcome)) +
               ", \"reason\": " + json_text(t.reason) +
               ", \"limit_mm\": " + fixed4(t.limit_mm) +
               ", \"before_mm\": " + fixed4(t.before_mm) +
               ", \"reserved_mm\": " + fixed4(t.reserved_mm) +
               ", \"after_mm\": " + fixed4(t.after_mm) +
               ", \"reserve_expansions\": " + std::to_string(t.reserve_expansions) +
               ", \"trial_expansions\": " + std::to_string(t.trial_expansions) + "}";
    }
    return out + "]";
}

BypassReservation reserve_bypass_paths(const Board& board, const RouterOptions& opt, const DecouplingLoopSpec& loop) {
    BypassReservation out;
    const int pads[] = {find_pad(board, loop.ic_supply_pin), find_pad(board, loop.cap_supply_pad),
                        find_pad(board, loop.cap_return_pad), find_pad(board, loop.ic_return_pin)};
    if (std::any_of(std::begin(pads), std::end(pads), [](int p) { return p < 0; })) {
        out.reason = "A pad of the loop is not on the board";
        return out;
    }
    auto net_of = [&](int k) { return board.pads[static_cast<std::size_t>(pads[k])].net; };
    const int supply = net_of(0);
    const int ret = net_of(3);
    if (supply < 0 || supply != net_of(1)) out.reason = "The two supply pads do not share a net";
    else if (ret < 0 || ret != net_of(2)) out.reason = "The two return pads do not share a net";
    else if (supply == ret) out.reason = "The supply and the return share a net";
    else if (pads[0] == pads[1] || pads[2] == pads[3]) out.reason = "A path needs two different pads";
    else out.reason = closed_net(board, opt, supply);
    if (out.reason.empty()) out.reason = closed_net(board, opt, ret);
    if (!out.reason.empty()) return out;

    // Route only the two pad pairs. Remove the pours of these nets, or the router
    // could join a pair through a plane. All other copper and pads stay in place.
    Board pair_board = board;
    auto set_pair = [&](int net, int a, int b) {
        pair_board.nets[static_cast<std::size_t>(net)].pads = {std::min(a, b), std::max(a, b)};
    };
    set_pair(supply, pads[0], pads[1]);
    set_pair(ret, pads[2], pads[3]);
    std::erase_if(pair_board.planes, [&](const Plane& p) { return p.net == supply || p.net == ret; });
    const auto routed = route_board(
        pair_board, detail::reserve_options(opt, {board.nets[static_cast<std::size_t>(supply)].name,
                                          board.nets[static_cast<std::size_t>(ret)].name}));
    out.expansions = routed.expansions;

    for (const int net : {supply, ret}) {
        const auto& nr = routed.nets[static_cast<std::size_t>(net)];
        if (nr.connections == 1 && nr.connections_routed == 1) continue;
        out.reason = std::string("No ") + (net == supply ? "supply" : "return") + " path";
        if (routed.stopped_early) out.reason += " in the expansion budget";
        else if (!nr.issues.empty()) out.reason += ": " + nr.issues.front();
        return out;
    }
    const auto audit = audit_sense_taps_board(pair_board, routed, {}, {loop});
    out.loop_mm = measured_mm(audit.decoupling_loops.front());
    if (!audit.passed()) {
        out.reason = "The reserved paths miss the limit: " + audit.decoupling_loops.front().reason;
        return out;
    }

    for (const int net : {supply, ret}) {
        const auto& nr = routed.nets[static_cast<std::size_t>(net)];
        for (const auto& w : nr.wires) out.copper.wires.push_back({net, w.layer, w.width, w.pts, true});
        for (const auto& v : nr.vias) {
            FixedVia via;
            via.net = net;
            via.padstack = v.padstack;
            via.pos = v.pos;
            via.locked = true;
            out.copper.vias.push_back(via);
        }
    }
    out.ok = true;
    return out;
}

RouterOptions detail::reserve_options(const RouterOptions& opt, std::vector<std::string> nets) {
    RouterOptions r = opt;
    r.only_nets = std::move(nets);
    r.only_parts.clear();
    r.skip_nets.clear();
    r.protected_nets.clear();
    r.reroute_nets.clear();
    r.reroute_box.reset();
    r.drop_dangling = false;
    r.incremental = 0;  // Old copper can join the pads by a long path. Find the direct one.
    r.auto_planes = false;
    r.power_stage_pours = false;
    r.zone_families.clear();
    r.plane_specs.clear();
    r.stitch_spacing_mm = 0;
    r.auto_stitch_pitch = false;
    r.power_width_fallback = false;
    r.pin_trees.clear();
    r.sense_taps.clear();  // The checks on the complete trial apply these contracts.
    r.gate_loops.clear();
    r.guide_polylines.clear();
    r.bus_net_order_override.clear();
    r.escalation = {};
    r.escape_planner = false;
    r.escape_lanes = false;
    r.bus_lane_orders = false;
    r.widen_kept.clear();
    r.global_route = false;
    // A fixed budget needs one thread. The result then does not depend on the thread count.
    r.threads = 1;
    r.portfolio = 1;
    r.speculate = 1;
    r.max_expansions = kBypassReserveExpansions;
    r.time_limit_s = 0;
    r.initial_session.clear();
    r.checkpoint = false;
    r.on_checkpoint = nullptr;
    r.live = false;
    r.live_view = nullptr;
    r.progress = nullptr;
    r.verify = true;
    return r;
}

Board detail::board_with_held(const Board& board, const BypassCopper& held) {
    Board work = board;
    work.fixed_wires.insert(work.fixed_wires.end(), held.wires.begin(), held.wires.end());
    work.fixed_vias.insert(work.fixed_vias.end(), held.vias.begin(), held.vias.end());
    return work;
}

std::string detail::adopt_held(const Board& board, const BypassCopper& held, RouteResult& result) {
    // The held copper follows the copper of the input, so the input keeps its indices.
    auto drop_tail = [](auto& removed, std::size_t input) {
        if (removed.size() <= input) return true;
        const auto tail = removed.begin() + static_cast<std::ptrdiff_t>(input);
        if (std::any_of(tail, removed.end(), [](auto r) { return r != 0; })) return false;
        removed.erase(tail, removed.end());
        return true;
    };
    if (!drop_tail(result.fixed_wire_removed, board.fixed_wires.size()) ||
        !drop_tail(result.fixed_via_removed, board.fixed_vias.size()))
        return "The router removed reserved copper";

    result.nets.resize(board.nets.size());
    std::map<int, NetRoute> reserved;
    for (const auto& w : held.wires) reserved[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : held.vias) reserved[v.net].vias.push_back({v.padstack, v.pos});
    for (const auto& [net, copper] : reserved) {
        auto& nr = result.nets[static_cast<std::size_t>(net)];
        nr.wires.insert(nr.wires.begin(), copper.wires.begin(), copper.wires.end());
        nr.vias.insert(nr.vias.begin(), copper.vias.begin(), copper.vias.end());
    }
    return {};
}

std::string detail::trial_fault(const Board& board, const Board& trial_board, const RouterOptions& opt,
                                const RouteResult& best, const RouteResult& trial,
                                const std::vector<Violation>& violations, const std::vector<int>& groups) {
    if (trial.stopped_early) return "The trial stopped early";
    auto lost_lock = [](const auto& items, const auto& was, const auto& now) {
        for (std::size_t i = 0; i < items.size() && i < now.size(); ++i)
            if (items[i].locked && now[i] && !(i < was.size() && was[i])) return true;
        return false;
    };
    if (lost_lock(board.fixed_wires, best.fixed_wire_removed, trial.fixed_wire_removed) ||
        lost_lock(board.fixed_vias, best.fixed_via_removed, trial.fixed_via_removed))
        return "The trial changed locked copper";
    std::vector<Violation> now;
    compute_stage_metrics(trial_board, trial, opt, &now);
    if (const int added = detail::count_new_violations(violations, now); added > 0)
        return "The trial adds " + std::to_string(added) + " violation(s)";
    // Equal counts can hide a different open pad. Compare the pads themselves.
    const auto joined = detail::joined_pad_groups(trial_board, trial);
    std::map<int, std::size_t> first;
    for (std::size_t p = 0; p < groups.size(); ++p) {
        if (groups[p] < 0) continue;
        const auto [it, added] = first.emplace(groups[p], p);
        if (!added && joined[p] != joined[it->second])
            return "The trial loses the connection of " + board.pads[p].ref + "-" + board.pads[p].pin;
    }
    return {};
}

std::vector<BypassTrial> run_bypass_trials(const Board& board, const RouterOptions& opt,
                                           const std::vector<DecouplingLoopSpec>& loops, RouteResult& best,
                                           const BypassHooks& hooks) {
    auto measure = [&](const RouteResult& result) {
        return audit_sense_taps_board(board, result, {}, loops).decoupling_loops;
    };
    std::vector<DecouplingLoopResult> kept = measure(best);
    std::vector<Violation> violations;
    std::vector<int> groups;
    bool have_baseline = false;
    BypassCopper held;

    // Give the cause if the trial is worse than the best result in any respect.
    auto fault = [&](const RouteResult& trial, std::size_t loop,
                     std::vector<DecouplingLoopResult>& after) -> std::string {
        if (auto cause = detail::trial_fault(board, board, opt, best, trial, violations, groups); !cause.empty()) return cause;
        after = measure(trial);
        if (!after[loop].passed) return "The loop misses the limit after routing: " + after[loop].reason;
        for (std::size_t i = 0; i < loops.size(); ++i)
            if (kept[i].passed && !after[i].passed)
                return "The trial breaks loop " + loop_label(loops[i]) + ": " + after[i].reason;
        return {};
    };

    auto run_trial = [&](std::size_t i, BypassTrial& t) {
        t.loop = loop_label(loops[i]);
        t.limit_mm = loops[i].max_loop_mm;
        if (best.stopped_early) {
            t.outcome = BypassOutcome::Rejected;
            t.reason = "The control stopped early";
            return;
        }
        t.before_mm = measured_mm(kept[i]);
        if (kept[i].passed) return;
        const auto reservation = reserve_bypass_paths(detail::board_with_held(board, held), opt, loops[i]);
        t.reserve_expansions = reservation.expansions;
        t.reserved_mm = reservation.loop_mm;
        if (!reservation.ok) {
            t.outcome = BypassOutcome::ReserveFailed;
            t.reason = reservation.reason;
            return;
        }
        if (!have_baseline) {
            compute_stage_metrics(board, best, opt, &violations);
            groups = detail::joined_pad_groups(board, best);
            have_baseline = true;
        }
        BypassCopper next = held;
        next.wires.insert(next.wires.end(), reservation.copper.wires.begin(), reservation.copper.wires.end());
        next.vias.insert(next.vias.end(), reservation.copper.vias.begin(), reservation.copper.vias.end());
        RouteResult trial;
        std::vector<DecouplingLoopResult> after;
        t.reason = hooks.route(next, trial);
        t.trial_expansions = trial.expansions;
        if (t.reason.empty()) t.reason = fault(trial, i, after);
        if (!after.empty()) t.after_mm = measured_mm(after[i]);
        if (!t.reason.empty()) {
            t.outcome = BypassOutcome::Rejected;
            return;
        }
        t.outcome = BypassOutcome::Kept;
        // The router counted the held copper as copper of the input. It is new copper.
        for (std::size_t n = 0; n < trial.nets.size() && n < best.nets.size(); ++n)
            trial.nets[n].connections_existing = best.nets[n].connections_existing;
        trial.connections_existing = best.connections_existing;
        trial.audit = detail::audit_copper(board, trial, opt);
        best = std::move(trial);
        held = std::move(next);
        kept = std::move(after);
        have_baseline = false;
        if (hooks.keep) hooks.keep();
    };
    std::vector<BypassTrial> trials;
    for (std::size_t i = 0; i < loops.size(); ++i)
        if (loops[i].reserve_before_routing) run_trial(i, trials.emplace_back());
    return trials;
}

}  // namespace kr
