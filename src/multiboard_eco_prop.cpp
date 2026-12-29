// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiboard_eco_prop.hpp"

#include "kr/input_sha256.hpp"

#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace kr {
namespace {
using namespace multiboard_eco;

struct Refusal {
    Status status;
    Endpoint endpoint;
};

void require(bool condition, Status status, const Endpoint& endpoint) {
    if (!condition) throw Refusal{status, endpoint};
}

const Connector& connector(const System& system, const Port& port) {
    const auto board = system.boards.find(port.board_id);
    require(board != system.boards.end() && board->second.connectors.contains(port.connector),
            Status::invalid_pin, {port, 0});
    return board->second.connectors.at(port.connector);
}

template <typename T>
auto& contact(T& system, const Endpoint& e) {
    return system.boards.at(e.port.board_id).connectors.at(e.port.connector).pins.at(e.pin - 1);
}

bool same_contract(const Signal& a, const Signal& b) {
    return a.system_net_name == b.system_net_name && a.voltage_domain == b.voltage_domain &&
           a.diff_pair_role == b.diff_pair_role && a.pair_id == b.pair_id && a.max_current_A == b.max_current_A;
}

void check_pin(const Pin& pin, const Endpoint& e) {
    const auto& s = pin.signal;
    require(std::isfinite(pin.current_limit_A) && pin.current_limit_A >= 0 &&
            !pin.allowed_domains.contains(""), Status::invalid_pin, e);
    if (s == Signal{}) return;
    require(!s.system_net_name.empty() && !s.local_net_name.empty() && !s.voltage_domain.empty() &&
            s.direction >= Direction::passive && s.direction <= Direction::bidirectional &&
            std::isfinite(s.max_current_A) && s.max_current_A >= 0, Status::invalid_pin, e);
    require(pin.allowed_domains.empty() || pin.allowed_domains.contains(s.voltage_domain),
            Status::voltage_mismatch, e);
    require(pin.current_limit_A == 0 || pin.current_limit_A >= s.max_current_A, Status::overcurrent, e);
    require(s.diff_pair_role >= Polarity::none && s.diff_pair_role <= Polarity::negative &&
            (s.diff_pair_role == Polarity::none) == s.pair_id.empty(), Status::broken_pair, e);
}

void check_pairs(const Port& port, const Connector& c) {
    std::map<std::string, std::vector<std::size_t>> pairs;
    for (std::size_t i = 0; i < c.pins.size(); ++i) {
        const auto& id = c.pins[i].signal.pair_id;
        if (!id.empty()) pairs[id].push_back(i);
    }
    for (const auto& [id, row] : pairs) {
        const Endpoint e{port, row.front() + 1};
        require(row.size() == 2 && row[1] == row[0] + 1, Status::broken_pair, e);
        const auto& p = c.pins[row[0]].signal;
        const auto& n = c.pins[row[1]].signal;
        require(p.diff_pair_role != n.diff_pair_role && p.system_net_name != n.system_net_name &&
                p.voltage_domain == n.voltage_domain && p.direction == n.direction, Status::broken_pair, e);
    }
}

std::size_t mapped_pin(const Mate& mate, std::size_t pin, std::size_t count) {
    const auto& map = mate.pin_map;
    const Endpoint e{mate.a, pin};
    switch (mate.mapping) {
    case Mapping::direct_stack_mirror:
        require(map.empty(), Status::invalid_mapping, e);
        return count - pin + 1;
    case Mapping::one_to_one_cable:
        require(map.empty(), Status::invalid_mapping, e);
        return pin;
    case Mapping::crossover_tx_rx_swap: {
        require(map.empty() || map.size() == 2, Status::invalid_mapping, e);
        const auto tx = map.empty() ? 1 : map[0];
        const auto rx = map.empty() ? 2 : map[1];
        require(tx && rx && tx <= count && rx <= count && tx != rx, Status::invalid_mapping, e);
        return pin == tx ? rx : pin == rx ? tx : pin;
    }
    case Mapping::keyed_pin_map:
        require(map.size() == count, Status::invalid_mapping, e);
        return map[pin - 1];
    }
    throw Refusal{Status::invalid_mapping, e};
}

// Build one undirected graph from the *old* copper and the mating tables.
// Local fan-out uses a star, so a rail with many contacts costs linear space.
using Graph = std::map<Endpoint, std::vector<Endpoint>>;
void join(Graph& graph, const Endpoint& a, const Endpoint& b) {
    graph[a].push_back(b);
    graph[b].push_back(a);
}

void add_boards(const System& system, Graph& graph) {
    require(!system.boards.empty(), Status::invalid_snapshot, {});
    for (const auto& [id, board] : system.boards) {
        const auto& sha = board.snapshot_sha256;
        require(!id.empty() && sha.size() == 64 && sha.find_first_not_of("0123456789abcdef") == std::string::npos &&
                !board.connectors.empty(), Status::invalid_snapshot, {{id, {}}, 0});
        std::map<std::string, Endpoint> local, names;
        for (const auto& [ref, c] : board.connectors) {
            const Port port{id, ref};
            require(!ref.empty() && !c.key.empty() && !c.pins.empty(), Status::invalid_pin, {port, 0});
            for (std::size_t i = 0; i < c.pins.size(); ++i) {
                const Endpoint e{port, i + 1};
                check_pin(c.pins[i], e);
                const auto& s = c.pins[i].signal;
                if (s.system_net_name.empty()) continue;
                const auto [it, first] = local.emplace(s.local_net_name, e);
                if (!first) {
                    require(same_contract(contact(system, it->second).signal, s), Status::signal_mismatch, e);
                    join(graph, it->second, e);
                }
                const auto [name, unique] = names.emplace(s.system_net_name, e);
                require(unique || contact(system, name->second).signal.local_net_name == s.local_net_name,
                        Status::ambiguous_edit, e);
            }
            check_pairs(port, c);
        }
    }
}

void add_mates(const System& system, Graph& graph, Audit& audit) {
    std::set<Port> used;
    for (const auto& [id, mate] : system.mates) {
        const auto& a = connector(system, mate.a);
        const auto& b = connector(system, mate.b);
        require(!id.empty() && used.insert(mate.a).second && used.insert(mate.b).second,
                Status::invalid_mapping, {mate.a, 0});
        require(a.key == b.key, Status::key_mismatch, {mate.b, 0});
        require(a.pins.size() == b.pins.size(), Status::pin_count_mismatch, {mate.b, 0});
        std::set<std::size_t> targets;
        for (std::size_t i = 1; i <= a.pins.size(); ++i) {
            const Endpoint from{mate.a, i};
            const Endpoint to{mate.b, mapped_pin(mate, i, a.pins.size())};
            require(to.pin && to.pin <= b.pins.size() && targets.insert(to.pin).second,
                    Status::invalid_mapping, from);
            join(graph, from, to);
            ++audit.checked_contacts;
            const auto& x = contact(system, from).signal;
            const auto& y = contact(system, to).signal;
            if (same_contract(x, y)) continue;
            const bool open = x.system_net_name.empty() || y.system_net_name.empty();
            if (open) ++audit.opens;
            else ++audit.mismatches;
            if (audit.status == Status::ok) {
                audit.status = open ? Status::open_signal : Status::signal_mismatch;
                if (!open && x.voltage_domain != y.voltage_domain) audit.status = Status::voltage_mismatch;
                audit.witness = to;
            }
        }
    }
    for (const auto& [id, board] : system.boards) {
        for (const auto& [ref, c] : board.connectors) {
            const Port port{id, ref};
            if (!used.contains(port)) {
                audit.opens += c.pins.size();
                if (audit.status == Status::ok) {
                    audit.status = Status::open_signal;
                    audit.witness = {port, 1};
                }
            }
        }
    }
}

using Components = std::vector<std::vector<Endpoint>>;

Audit inspect(const System& system, Components& components) {
    Audit audit;
    try {
        Graph graph;
        add_boards(system, graph);
        add_mates(system, graph, audit);
        if (audit.status != Status::ok) return audit;
        std::set<Endpoint> visited;
        for (const auto& [root, edges] : graph) {
            if (!visited.insert(root).second) continue;
            auto& group = components.emplace_back();
            group.push_back(root);
            bool driven = false;
            for (std::size_t i = 0; i < group.size(); ++i) {
                const auto& e = group[i];
                if (contact(system, e).signal.direction == Direction::out) {
                    require(!driven, Status::driver_contention, e);
                    driven = true;
                }
                for (const auto& next : graph.at(e)) {
                    if (visited.insert(next).second) group.push_back(next);
                }
            }
        }
    } catch (const Refusal& error) {
        audit.status = error.status;
        audit.witness = error.endpoint;
    }
    return audit;
}

using Net = std::pair<std::string, std::string>;

// The alias belongs to the board, but direction belongs to the particular
// connector. A pass-through contact can share an input's net and stay passive.
Signal propagated(const System& baseline, const std::map<Net, std::string>& aliases,
                  const Endpoint& e, const Signal& requested) {
    if (requested == Signal{}) return {};
    const auto& old = contact(baseline, e).signal;
    Signal next = requested;
    next.direction = old.direction;
    const auto alias = aliases.find({e.port.board_id, requested.system_net_name});
    if (alias != aliases.end()) next.local_net_name = alias->second;
    else if (old.local_net_name.empty() || old.local_net_name == old.system_net_name)
        next.local_net_name = requested.system_net_name;
    else next.local_net_name = old.local_net_name;
    if (old.system_net_name != requested.system_net_name) {
        const Signal* match = nullptr;
        for (const auto& pin : connector(baseline, e.port).pins) {
            if (pin.signal.system_net_name == requested.system_net_name) {
                require(!match, Status::ambiguous_edit, e);
                match = &pin.signal;
            }
        }
        if (match) next.direction = match->direction;
    }
    return next;
}

void propagate(const System& baseline, const Components& groups, const std::vector<Edit>& edits, System& staged) {
    std::map<Endpoint, Signal> requested;
    for (const auto& edit : edits) {
        const auto& e = edit.endpoint;
        require(e.pin && e.pin <= connector(baseline, e.port).pins.size(), Status::invalid_pin, e);
        require(requested.emplace(e, edit.replacement).second, Status::ambiguous_edit, e);
    }
    std::map<Net, std::string> aliases;
    for (const auto& group : groups) {
        for (const auto& e : group) {
            const auto& s = contact(baseline, e).signal;
            if (!s.system_net_name.empty()) aliases.emplace(Net{e.port.board_id, s.system_net_name}, s.local_net_name);
        }
    }
    // Never let a one-sided rename merge two previously distinct circuits.
    std::map<Net, Endpoint> owners;
    for (const auto& group : groups) {
        const Signal* change = nullptr;
        for (const auto& e : group) {
            if (const auto it = requested.find(e); it != requested.end()) {
                require(!change || same_contract(*change, it->second), Status::ambiguous_edit, e);
                change = &it->second;
            }
        }
        for (const auto& e : group) {
            const auto& pin = contact(baseline, e);
            auto& next = contact(staged, e).signal;
            if (change) {
                const auto it = requested.find(e);
                next = it == requested.end() ? propagated(baseline, aliases, e, *change) : it->second;
                if (pin.allowed_domains.empty() && !pin.signal.voltage_domain.empty() &&
                    !next.system_net_name.empty() &&
                    (it == requested.end() || pin.signal.direction == Direction::in)) {
                    require(pin.signal.voltage_domain == next.voltage_domain, Status::voltage_mismatch, e);
                }
            }
            if (!next.system_net_name.empty()) {
                const auto [it, unique] = owners.emplace(Net{e.port.board_id, next.system_net_name}, group.front());
                require(unique || it->second == group.front(), Status::ambiguous_edit, e);
            }
        }
    }
}

// Bind the projected revision to its parent snapshot and the ordered changes.
// Lengths delimit arbitrary names. Encode current as binary64, independent of locale.
std::string result_digest(const BoardPatch& patch) {
    std::string bytes = "multiboard-eco-v1";
    const auto append = [&](const std::string& s) { bytes += std::to_string(s.size()) + ":" + s; };
    append(patch.board_id);
    append(patch.baseline_sha256);
    append(std::to_string(patch.revision));
    for (const auto& change : patch.changes) {
        append(change.endpoint.port.connector);
        append(std::to_string(change.endpoint.pin));
        const auto& s = change.after;
        append(s.system_net_name);
        append(s.local_net_name);
        append(s.voltage_domain);
        append(s.pair_id);
        bytes += static_cast<char>(s.direction);
        bytes += static_cast<char>(s.diff_pair_role);
        append(std::to_string(std::bit_cast<std::uint64_t>(s.max_current_A)));
    }
    return input_sha256(bytes);
}

std::vector<BoardPatch> manifest(const System& baseline, const System& staged) {
    std::vector<BoardPatch> patches;
    for (const auto& [id, board] : baseline.boards) {
        BoardPatch patch{id, board.revision, board.snapshot_sha256, {}, {}};
        for (const auto& [ref, c] : board.connectors) {
            for (std::size_t i = 0; i < c.pins.size(); ++i) {
                const Endpoint e{{id, ref}, i + 1};
                const auto& before = c.pins[i].signal;
                const auto& after = contact(staged, e).signal;
                if (before != after) patch.changes.push_back({e, before, after});
            }
        }
        if (!patch.changes.empty()) {
            require(board.revision != std::numeric_limits<std::uint64_t>::max(), Status::invalid_snapshot,
                    patch.changes.front().endpoint);
            patch.result_sha256 = result_digest(patch);
            patches.push_back(std::move(patch));
        }
    }
    return patches;
}

Status publish(System& live, const System& baseline, const Preview& plan, bool undo, const Cancel& cancel) {
    if (plan.audit().status != Status::ok) return plan.audit().status;
    System staged = baseline;
    for (const auto& patch : plan.patches()) {
        if (cancel && cancel()) return Status::cancelled;
        auto& board = staged.boards.at(patch.board_id);
        ++board.revision;
        board.snapshot_sha256 = patch.result_sha256;
        for (const auto& change : patch.changes) contact(staged, change.endpoint).signal = change.after;
    }
    const auto audit = MultiBoardEcoPropagator::audit(staged);
    if (audit.status != Status::ok) return audit.status;
    if (cancel && cancel()) return Status::cancelled;
    if (live != (undo ? staged : baseline)) return Status::conflict_hold;
    if (undo) staged = baseline;
    std::swap(live, staged);
    return Status::ok;
}

}  // namespace

multiboard_eco::Audit MultiBoardEcoPropagator::audit(const System& system) {
    Components groups;
    return inspect(system, groups);
}

multiboard_eco::Preview MultiBoardEcoPropagator::preview(const System& baseline, const std::vector<Edit>& edits) {
    Preview plan;
    Components groups;
    plan.audit_ = inspect(baseline, groups);
    if (plan.audit_.status != Status::ok) return plan;
    try {
        System staged = baseline;
        propagate(baseline, groups, edits, staged);
        plan.audit_ = audit(staged);
        if (plan.audit_.status == Status::ok) {
            plan.patches_ = manifest(baseline, staged);
            plan.baseline_ = baseline;
        }
    } catch (const Refusal& error) {
        plan.audit_.status = error.status;
        plan.audit_.witness = error.endpoint;
    }
    return plan;
}

multiboard_eco::Status MultiBoardEcoPropagator::apply(System& live, const Preview& plan, const Cancel& cancel) {
    return publish(live, plan.baseline_, plan, false, cancel);
}

multiboard_eco::Status MultiBoardEcoPropagator::undo(System& live, const Preview& plan, const Cancel& cancel) {
    return publish(live, plan.baseline_, plan, true, cancel);
}

}  // namespace kr
