// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_placement_proposer.hpp"

#include "kr/board_input.hpp"
#include "kr/cross_format.hpp"
#include "kr/dru_rules.hpp"
#include "kr/floorplan_check.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <future>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {

std::string placement_model_sha256(const PlacementAdviceModel& model) {
    // Length prefixes separate arbitrary selectors. Encode binary64 values
    // by bit pattern so locale and decimal rounding cannot alter the fit.
    std::string bytes = "placement-v1";
    auto field = [&](const std::string& s) { bytes += std::to_string(s.size()) + ":" + s; };
    auto number = [&](double x) { field(std::to_string(std::bit_cast<std::uint64_t>(x))); };
    field(model.family);
    field(model.abstain ? "1" : "0");
    number(model.cost_per_mm);
    number(model.cost_per_shared_cell);
    number(model.error_bound);
    for (const auto& [selector, p] : model.positions_um) {
        field(selector);
        number(p.x);
        number(p.y);
    }
    return input_sha256(bytes);
}

namespace {

bool usable(const PlacementAdviceModel& model, const PlacementAdviceOptions& opt) {
    const auto valid = [](double x) { return std::isfinite(x) && x >= 0; };
    for (const auto& [id, p] : model.positions_um) {
        if (id.empty() || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    }
    return !model.abstain && !model.family.empty() && model.family == opt.family &&
           valid(model.cost_per_mm) && valid(model.cost_per_shared_cell) && valid(model.error_bound) &&
           (opt.mode == PlacementAdviceMode::Positions || model.cost_per_mm > 0 || model.cost_per_shared_cell > 0) &&
           (opt.mode == PlacementAdviceMode::Cost || !model.positions_um.empty());
}

// Each net contributes once per region in its pin bounding box.
// The estimate uses no route outcomes.
struct Demand {
    Box bounds;
    std::array<int, 256> cells{};
    long long shared = 0;

    static int cell(double p, double lo, double hi) {
        return static_cast<int>(std::clamp(16 * (p - lo) / (hi - lo), 0.0, 15.0));
    }

    explicit Demand(const PlacerBoard& board) : bounds(board.outline_bbox()) {
        std::map<std::string, Box> spans;
        for (const auto& part : board.parts) {
            for (const auto& pin : part.pins) {
                if (!pin.net_name.empty()) spans[pin.net_name].add(placer_part_pin_world(part, pin));
            }
        }
        for (const auto& [name, box] : spans) {
            const int x1 = cell(box.x1, bounds.x0, bounds.x1);
            const int y1 = cell(box.y1, bounds.y0, bounds.y1);
            for (int y = cell(box.y0, bounds.y0, bounds.y1); y <= y1; ++y) {
                for (int x = cell(box.x0, bounds.x0, bounds.x1); x <= x1; ++x) {
                    shared += cells[16 * y + x]++;
                }
            }
        }
    }

    // Leave a contested region only for a less busy neighbour. Resolve
    // ties by row and column before the CPU legalizes the target.
    Vec2 spread(Vec2 target) const {
        const int x = cell(target.x, bounds.x0, bounds.x1);
        const int y = cell(target.y, bounds.y0, bounds.y1);
        int best = cells[16 * y + x];
        if (best < 2) return target;
        for (int j = std::max(0, y - 1); j <= std::min(15, y + 1); ++j) {
            for (int i = std::max(0, x - 1); i <= std::min(15, x + 1); ++i) {
                const int count = cells[16 * j + i];
                if (count >= best) continue;
                best = count;
                target = {bounds.x0 + (i + 0.5) * (bounds.x1 - bounds.x0) / 16,
                          bounds.y0 + (j + 0.5) * (bounds.y1 - bounds.y0) / 16};
            }
        }
        return target;
    }
};

// Move towards the other pins of each net. Use the same frozen pin positions
// for all parts. The second start leaves more room around the common target.
PlacerBoard affinity_start(const PlacerBoard& input, const std::vector<std::uint8_t>& movable,
                           double fraction) {
    struct Centre {
        Vec2 sum;
        int count = 0;
    };
    std::map<std::string, Centre> nets;
    for (const auto& part : input.parts) {
        for (const auto& pin : part.pins) {
            if (pin.net_name.empty()) continue;
            auto& net = nets[pin.net_name];
            net.sum = net.sum + placer_part_pin_world(part, pin);
            ++net.count;
        }
    }
    PlacerBoard start = input;
    for (std::size_t i = 0; i < input.parts.size(); ++i) {
        if (!movable[i]) continue;
        const auto& part = input.parts[i];
        Centre delta;
        for (const auto& pin : part.pins) {
            const auto it = nets.find(pin.net_name);
            if (it == nets.end() || it->second.count < 2) continue;
            const auto& net = it->second;
            const auto here = placer_part_pin_world(part, pin);
            delta.sum = delta.sum + (net.sum - here * net.count) * (1.0 / (net.count - 1));
            ++delta.count;
        }
        if (delta.count) start.parts[i].pos_um = part.pos_um + delta.sum * (fraction / delta.count);
    }
    return start;
}

bool apply_example(PlacerBoard& seed, const PlacementAdviceModel& model,
                   const std::vector<std::uint8_t>& movable) {
    const auto ids = resolve_placer_identities(seed);
    std::set<std::size_t> seen;
    for (const auto& [selector, position] : model.positions_um) {
        const auto match = resolve_part_selector(ids, selector);
        if (match.kind != PartMatchKind::Unique || !movable[match.index] ||
            !seen.insert(match.index).second)
            return false;
        seed.parts[match.index].pos_um = position;
    }
    return true;
}

struct Candidate {
    KiCadPcb pcb;
    Board board;
    double hpwl_mm;
    long long shared;
};

// Check again after the native writer rounds the poses. The native checker
// evaluates individual courtyard and edge rules, including unresolved rules.
std::optional<Candidate> checked_copy(const KiCadPcb& source, const PlacementBoard& initial,
                                      const PlacerBoard& reference, const PlacerBoard& seed,
                                      const PlacementAdviceOptions& opt) {
    const auto moves = extract_placement_moves(initial, seed);
    const auto written = apply_placement_moves_to_pcb_text(source.raw_text, moves);
    if (!written.ok) return std::nullopt;
    auto pcb = read_kicad_pcb(written.pcb_text);
    const auto placed = extract_placement_board(pcb);
    const auto actual = build_placer_board_from_placement(placed, pcb, &opt.rules);
    if (actual.parts.size() != reference.parts.size()) return std::nullopt;
    std::map<std::string, Vec2> group_moves;
    for (std::size_t i = 0; i < actual.parts.size(); ++i) {
        const auto& part = actual.parts[i];
        const auto& orig = reference.parts[i];
        if (orig.ref != part.ref || orig.uuid != part.uuid ||
            (orig.side != part.side && (!opt.placer.allow_side_flip || !orig.allow_side_flip)) ||
            (opt.placer.quarter_turns_only && part.angle_deg != orig.angle_deg &&
             std::fmod(part.angle_deg, 90.0) != 0.0)) return std::nullopt;
        // Keep grouped parts in the same relative pose, even in an unlocked group.
        for (const auto& group : initial.parts[*orig.source_order].group_ids) {
            const Vec2 delta = part.pos_um - orig.pos_um;
            const auto [it, inserted] = group_moves.emplace(group, delta);
            if ((!inserted && norm(it->second - delta) > kZeroGap) ||
                part.side != orig.side || part.angle_deg != orig.angle_deg) return std::nullopt;
        }
    }
    if (!validate_placer_board(actual, opt.placer) ||
        !verify_placement_legality(actual, opt.floorplan, opt.placer, &reference).ok ||
        !check_placement_legality(placed, &opt.rules).violations.empty() ||
        !check_floorplan_rules(pcb, opt.floorplan, &opt.rules, opt.placer).ok()) return std::nullopt;
    auto board = build_router_board_from_kicad_pcb(pcb, placed, &opt.rules);
    return Candidate{std::move(pcb), std::move(board), compute_weighted_hpwl(actual) / 1000, Demand(actual).shared};
}

RouterOptions route_options(const PlacementAdviceOptions& opt) {
    RouterOptions router;
    const auto& rules = opt.rules.board_rules;
    router.grid_um = opt.grid_um;
    router.threads = 1;  // An expansion limit needs a single worker per route.
    router.verify = true;
    router.max_expansions = opt.full_budget;
    router.edge_clearance_um = std::max({router.edge_clearance_um, opt.placer.copper_to_edge_um,
                                         rules.min_copper_edge_clearance_um.value_or(0)});
    router.min_clearance_um = rules.min_clearance_um.value_or(0);
    router.hole_clearance_um = std::max(router.hole_clearance_um, rules.min_hole_clearance_um.value_or(0));
    router.hole_to_hole_um = std::max(router.hole_to_hole_um, rules.min_hole_to_hole_um.value_or(0));
    return router;
}

PlacementRouteMetrics measure(const Board& board, const RouteResult& result, const RouterOptions& router) {
    PlacementRouteMetrics metrics;
    metrics.expansions = result.expansions;
    metrics.connections = result.connections;
    metrics.vias = result.audit.vias;
    metrics.wire_mm = result.audit.track_mm;
    if (result.stopped_early || result.connections_off_board || !result.existing_violations.empty() ||
        !verify_routes(board, result, router).empty()) return metrics;
    metrics.verified = true;
    // Count only whole connected nets. A full proposal must join every pad,
    // so it cannot exchange one connected group for a different group.
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        const auto n = board.nets[i].pads.size();
        if (n > 1 && check_copper_connected(board, result, static_cast<int>(i)))
            metrics.clean_connections += static_cast<int>(n - 1);
    }
    metrics.complete = metrics.connections > 0 && metrics.clean_connections == metrics.connections &&
                       result.connections_routed == result.connections;
    return metrics;
}

bool better(const PlacementRouteMetrics& a, const PlacementRouteMetrics& b) {
    return a.complete && b.verified && a.connections == b.connections &&
           (a.clean_connections > b.clean_connections ||
            (a.clean_connections == b.clean_connections && a.expansions < b.expansions));
}

}  // namespace

PlacementAdvice propose_ai_placement(const KiCadPcb& input, const PlacementAdviceOptions& opt,
                                     const PlacementAdviceModel* model, const PlacementCertification& certify) try {
    PlacementAdvice out;
    auto fallback = [&](const char* reason) {
        out.reason = reason;
        return out;
    };
    if (opt.mode == PlacementAdviceMode::Off) return fallback("disabled");
    if (!model || !usable(*model, opt) || placement_model_sha256(*model) != opt.approved_model_sha256)
        return fallback("model unavailable");
    if (input_sha256(input.raw_text) != opt.revision_sha256) return fallback("stale board");
    if (!(opt.grid_um > 0 && std::isfinite(opt.grid_um)) || opt.trial_passes <= 0 ||
        opt.trial_budget <= 0 || opt.full_budget < opt.trial_budget || opt.threads < 1 ||
        opt.placer.mode == PlacerMode::Off || !opt.placer.require_courtyard_in_outline ||
        !input.segments.empty() || !input.arcs.empty() || !input.vias.empty() ||
        std::any_of(opt.rules.placement_rules.begin(), opt.rules.placement_rules.end(),
                    [](const auto& rule) { return !rule.problem.empty(); }))
        return fallback("unsupported input");

    const auto initial = extract_placement_board(input);
    const auto reference = build_placer_board_from_placement(initial, input, &opt.rules);
    const auto& fp = opt.floorplan;
    const auto& options = opt.placer;
    const auto cpu = place_board(reference, fp, options);
    if (!cpu.ok) return fallback("CPU placement failed");
    const auto movable = classify_movable_mask(reference, options.mode, &fp);
    const bool learned = opt.mode != PlacementAdviceMode::Positions;
    std::map<std::string, Candidate> candidates;
    auto trial = route_options(opt);
    trial.max_iterations = opt.trial_passes;

    bool invalid_score = false;
    auto add = [&](const std::string& id, PlacerBoard seed, bool legalize) {
        auto reject = [&] { out.rejected.push_back(id); };
        if (legalize && !legalize_placement(seed, fp, options, reference)) return reject();
        if (!verify_placement_legality(seed, fp, options, &reference).ok) return reject();
        auto copy = checked_copy(input, initial, reference, seed, opt);
        if (!copy) return reject();
        for (const auto& [other, candidate] : candidates) {
            if (candidate.pcb.raw_text == copy->pcb.raw_text) return;
        }
        PlacementAlternative row;
        row.id = id;
        row.hpwl_mm = copy->hpwl_mm;
        row.shared_cells = copy->shared;
        row.cost = learned ? model->cost_per_mm * row.hpwl_mm + model->cost_per_shared_cell * row.shared_cells
                           : row.hpwl_mm;
        if (!std::isfinite(row.cost + model->error_bound)) {
            invalid_score = true;
            return reject();
        }
        candidates.emplace(id, std::move(*copy));
        out.ranked.push_back(row);
    };
    add("cpu", cpu.board, false);
    if (!candidates.contains("cpu")) return fallback("CPU placement failed verification");
    add("input", reference, false);
    if (opt.mode != PlacementAdviceMode::Cost) {
        auto seed = reference;
        // An explicit pose is a claim. Reject an illegal claim before the
        // legalizer can silently turn it into a different example.
        if (apply_example(seed, *model, movable) && verify_placement_legality(seed, fp, options, &reference).ok &&
            check_placer_part_rules(seed, fp).ok())
            add("example", std::move(seed), true);
        else
            out.rejected.push_back("example");
    }
    if (learned) {
        add("affinity", affinity_start(reference, movable, 0.875), true);
        auto spread = affinity_start(reference, movable, 0.5);
        const Demand demand(spread);
        for (std::size_t i = 0; i < spread.parts.size(); ++i) {
            auto& part = spread.parts[i];
            if (movable[i]) part.pos_um = demand.spread(part.pos_um);
        }
        add("spread", std::move(spread), true);
    }
    if (invalid_score) return fallback("invalid cost");
    // Each worker writes one set of disjoint rows. Join before ranking.
    const auto workers = std::min(out.ranked.size(), static_cast<std::size_t>(opt.threads));
    const auto run = [&](std::size_t start) {
        for (auto i = start; i < out.ranked.size(); i += workers) {
            auto& row = out.ranked[i];
            row.trial = run_placement_trial(std::as_const(candidates).at(row.id).board, trial, opt.trial_budget);
        }
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, run, i));
    run(0);
    for (auto& job : jobs) job.get();
    std::sort(out.ranked.begin(), out.ranked.end(), [](const auto& a, const auto& b) {
        const auto key = [](const auto& r) {
            return std::tie(r.trial.budget_reached, r.trial.failed_connections, r.trial.contested_cells,
                            r.cost, r.hpwl_mm, r.id);
        };
        return key(a) < key(b);
    });
    const auto& first = out.ranked.front();
    if (first.trial.budget_reached) return fallback("short trials incomplete");
    if (learned) {
        for (const auto& row : out.ranked) {
            if (row.id != first.id && std::abs(row.cost - first.cost) <= 2 * model->error_bound)
                return fallback("cost intervals overlap");
        }
    }

    // Route the best prediction and both controls at the same full limit.
    // Neither a short trial nor an uncertain prediction can authorize a move.
    bool certified = false;
    for (auto& row : out.ranked) {
        if (row.id != "cpu" && row.id != "input" && row.id != first.id) continue;
        const auto& copy = candidates.at(row.id);
        auto router = route_options(opt);
        auto engine = DruRuleEngine::compile(copy.pcb, opt.rules);
        if (!engine.ok()) return fallback("invalid routing rules");
        router.dru_engine = &engine;
        const auto route = route_board(copy.board, router);
        row.full = measure(copy.board, route, router);
        if (row.id == first.id && row.id != "cpu" && row.full->complete && certify)
            certified = certify(input, copy.pcb, opt.rules, copy.board, route);
    }
    if (first.id == "cpu") return fallback("CPU placement ranks first");
    for (const auto& row : out.ranked) {
        if (row.full && row.id != first.id && !better(*first.full, *row.full))
            return fallback("no verified gain");
    }
    if (!certified) return fallback("independent checks incomplete");
    out.winner = first.id;
    out.proposed_pcb = candidates.at(first.id).pcb.raw_text;
    return out;
} catch (const std::exception& error) {
    PlacementAdvice failed;
    failed.reason = error.what();
    return failed;
}

}  // namespace kr
