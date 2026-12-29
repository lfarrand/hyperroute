// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_route_proposals.hpp"

#include "kr/board_input.hpp"
#include "kr/ses_writer.hpp"
#include "kr/variant_portfolio.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <exception>
#include <locale>
#include <numeric>
#include <sstream>
#include <utility>

namespace kr {
namespace detail {

class TrialViaPrices {
public:
    std::vector<std::vector<float>> rows;
};

const float* trial_via_row(const TrialViaPrices& prices, int net) {
    return prices.rows.at(static_cast<std::size_t>(net)).data();
}

}  // namespace detail

namespace {

bool digest_format(const std::string& s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool compatible(const RouterOptions& o) {
    return o.verify && !o.live && !o.live_view && !o.live_stop_source && !o.wave_capture && !o.surface_routing &&
           !o.cancel && !o.progress && !o.on_checkpoint && !o.checkpoint && !o.profile_clock &&
           !o.bga_escape_scorer && !o.bga_layer_scorer && !o.gpu_escape_macros && !o.gpu_mis_advisory &&
           o.time_limit_s == 0 && o.portfolio == 1 && o.speculate == 1 && !o.parallel_astar &&
           o.search_contract == SearchContract::Off && !o.trial_via_prices && !o.power_width_fallback &&
           !o.bus_corridors && !o.bus_lane_orders && !o.bus_lane_order_override_active &&
           o.bus_net_order_override.empty() && !o.bus_serial_pass0 && !o.escape_lanes &&
           o.reroute_nets.empty() && !o.reroute_box && !o.drop_dangling && o.widen_kept.empty() &&
           !o.arc_fillets && o.gate_loops.empty() && std::isfinite(o.via_cost) && o.via_cost >= 0;
}

struct Proposal {
    RouteTrialSource source;
    std::vector<int> order;
    detail::TrialViaPrices prices;
};

using Groups = std::vector<std::vector<int>>;

std::optional<Proposal> freeze(const Board& board, const Groups& groups, const RouteProposalModel* model) {
    const auto n = board.nets.size();
    Proposal proposal{model ? RouteTrialSource::Imitation : RouteTrialSource::Heuristic, {}, {}};
    std::vector<double> priority(n);
    proposal.prices.rows.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (model) {
            const auto& row = model->rows[i];
            priority[row.net] = row.priority;
            auto& dst = proposal.prices.rows[row.net];
            dst.clear();
            dst.reserve(row.via_multipliers.size());
            for (double mult : row.via_multipliers) dst.push_back(static_cast<float>(mult));
        } else {
            priority[i] = static_cast<double>(board.nets[i].pads.size());
            proposal.prices.rows[i].assign(board.layers.size(), 4.0f);
        }
    }

    // Treat each bus or pair as one block at its highest member's priority.
    // Overlapping declarations do not define a unique block.
    std::vector<const std::vector<int>*> block(n);
    for (const auto& group : groups) {
        if (group.size() < 2) return std::nullopt;
        for (int id : group) {
            if (id < 0 || static_cast<std::size_t>(id) >= n || block[id]) return std::nullopt;
            block[id] = &group;
        }
    }
    std::vector<int> ids(n);
    std::iota(ids.begin(), ids.end(), 0);
    std::sort(ids.begin(), ids.end(), [&](int a, int b) {
        return priority[a] == priority[b] ? a < b : priority[a] > priority[b];
    });
    std::vector<bool> placed(n);
    for (int id : ids) {
        if (placed[id]) continue;
        if (block[id]) {
            for (int member : *block[id]) {
                proposal.order.push_back(member);
                placed[member] = true;
            }
        } else {
            proposal.order.push_back(id);
        }
    }
    return proposal;
}

std::optional<RouteTrialChecks> check_trial(const Board& board, const RouterOptions& options, const RouteResult& result,
                             const RouteProposalRequest& request, RouteTrialRecord& trial) {
    trial.routed = result.connections_routed;
    trial.expansions = result.expansions;
    trial.vias = result.audit.vias;
    if (result.stopped_early || result.pass_budget_stopped || result.nets.size() != board.nets.size() ||
        !result.fixed_wire_kept_parts.empty() ||
        std::any_of(result.fixed_wire_removed.begin(), result.fixed_wire_removed.end(), [](auto x) { return x; }) ||
        std::any_of(result.fixed_via_removed.begin(), result.fixed_via_removed.end(), [](auto x) { return x; }) ||
        !verify_routes(board, result, options).empty()) return {};

    // Reverse the item 135 comparison to count new physical pad joins.
    const RouteResult bare;
    if (count_lost_pad_connections(board, result, bare) < trial.routed - result.connections_existing) return {};
    std::ostringstream session;
    session.imbue(std::locale::classic());
    write_ses(session, board, result, "trial.ses", "input.dsn");
    trial.session_sha256 = input_sha256(session.str());
    RouteTrialChecks evidence;
    try {
        evidence = request.check(board, result, trial);
    } catch (const std::exception&) {
        // An unavailable independent checker cannot certify a route.
        return {};
    }
    if (evidence.revision_sha256 != request.revision_sha256 || evidence.session_sha256 != trial.session_sha256 ||
        evidence.kicad_version != "10.0.9" || !evidence.refilled_and_reloaded || !evidence.no_new_violations ||
        !evidence.connections_preserved || !evidence.locks_and_intent_preserved || !evidence.applicable_checks_passed ||
        !evidence.evaluation_allowed || !evidence.use_allowed) return {};
    return evidence;
}

RouteTrialDecision compare(const Board& board, const RouteResult& base, const RouteResult& candidate) {
    if (candidate.connections != base.connections || candidate.connections_routed < base.connections_routed ||
        count_lost_pad_connections(board, base, candidate) != 0) return RouteTrialDecision::LostConnection;
    const int gain = candidate.connections_routed - base.connections_routed;
    if (candidate.audit.vias > base.audit.vias || (gain == 0 && candidate.audit.vias == base.audit.vias))
        return RouteTrialDecision::NoGain;
    if (gain > 0 && count_lost_pad_connections(board, candidate, base) < gain)
        return RouteTrialDecision::Unverified;
    return RouteTrialDecision::Improved;
}

// One-example imitation. Learn the actions that won the comparison, with
// neutral weights for the action that was absent from the winning arm.
RouteProposalModel imitate(const Proposal& proposal, const RouteTrialRecord& winner, const std::string& revision) {
    RouteProposalModel model{1, revision, {}};
    for (int id : proposal.order) {
        const auto& prices = proposal.prices.rows[id];
        const double rank = winner.order.empty() ? 0 : static_cast<double>(proposal.order.size() - model.rows.size());
        RoutePreference row{id, rank, {prices.begin(), prices.end()}};
        if (winner.change == RouteTrialChange::Order) std::fill(row.via_multipliers.begin(), row.via_multipliers.end(), 1);
        model.rows.push_back(std::move(row));
    }
    return model;
}

}  // namespace

std::string route_model_digest(const Board& board, const RouteProposalModel& model) {
    if (model.version != 1 || !digest_format(model.revision_sha256) || model.rows.empty() ||
        model.rows.size() != board.nets.size() || board.layers.empty()) return {};
    std::vector<bool> seen(board.nets.size());
    std::ostringstream bytes;
    bytes.imbue(std::locale::classic());
    bytes << "route-proposal-v1 " << model.revision_sha256 << ' ' << model.rows.size() << ' ' << board.layers.size();
    for (const auto& layer : board.layers) bytes << ' ' << layer.name.size() << ' ' << layer.name;
    for (const auto& row : model.rows) {
        if (row.net < 0 || static_cast<std::size_t>(row.net) >= seen.size() || seen[row.net] ||
            !std::isfinite(row.priority) || row.via_multipliers.size() != board.layers.size()) return {};
        seen[row.net] = true;
        const auto& name = board.nets[row.net].name;
        bytes << ' ' << row.net << ' ' << name.size() << ' ' << name << ' ' << std::bit_cast<std::uint64_t>(row.priority);
        for (double price : row.via_multipliers) {
            if (!std::isfinite(price) || price < 1 || price > 4) return {};
            bytes << ' ' << std::bit_cast<std::uint64_t>(price);
        }
    }
    return input_sha256(bytes.str());
}

RouteProposalRun run_route_proposals(const Board& board, const RouterOptions options,
                                     const RouteProposalRequest request) {
    RouteProposalRun run;
    run.selected = route_board(board, options);
    if (!request.enabled) return run;

    auto& control = run.trials.emplace_back();
    if (!compatible(options) || board.nets.empty() || board.layers.empty()) {
        control.decision = RouteTrialDecision::Incompatible;
        return run;
    }
    if (!digest_format(request.revision_sha256) || !request.check) return run;
    if ((!request.model && !request.approved_model_sha256.empty()) ||
        (request.model && (request.model->revision_sha256 != request.revision_sha256 ||
                           !digest_format(request.approved_model_sha256) ||
                           route_model_digest(board, *request.model) != request.approved_model_sha256))) {
        control.decision = RouteTrialDecision::InvalidModel;
        return run;
    }

    std::vector<Proposal> proposals;
    auto fixed = freeze(board, request.ordered_groups, nullptr);
    if (!fixed) {
        control.decision = RouteTrialDecision::Incompatible;
        return run;
    }
    proposals.push_back(std::move(*fixed));
    if (request.model) proposals.push_back(*freeze(board, request.ordered_groups, &*request.model));

    const auto base_checks = check_trial(board, options, run.selected, request, control);
    if (!base_checks) return run;
    control.decision = RouteTrialDecision::Control;
    std::optional<RouteResult> best;
    for (const auto& proposal : proposals) {
        for (auto change : {RouteTrialChange::Order, RouteTrialChange::Prices, RouteTrialChange::Both}) {
            auto& trial = run.trials.emplace_back();
            trial.source = proposal.source;
            trial.change = change;
            RouterOptions arm = options;
            if (change != RouteTrialChange::Prices) {
                arm.bus_net_order_override = proposal.order;
                trial.order = proposal.order;
            }
            if (change != RouteTrialChange::Order) arm.trial_via_prices = &proposal.prices;
            auto candidate = route_board(board, arm);
            const auto checks = check_trial(board, options, candidate, request, trial);
            if (!checks) continue;
            trial.decision = compare(board, run.selected, candidate);
            if (trial.decision != RouteTrialDecision::Improved) continue;
            if (best && (trial.routed < best->connections_routed ||
                         (trial.routed == best->connections_routed && trial.vias >= best->audit.vias))) continue;
            run.winner = run.trials.size() - 1;
            best = std::move(candidate);
            run.learned.reset();
            if (base_checks->training_allowed && checks->training_allowed)
                run.learned = imitate(proposal, trial, request.revision_sha256);
        }
    }
    if (best) run.selected = std::move(*best);
    return run;
}

}  // namespace kr
