// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/variant_i2c_startup_audit.hpp"

#include <algorithm>
#include <array>
#include <compare>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Names = std::set<std::string>;
using Copper = std::map<std::string, std::vector<const VariantTrace*>>;
using Parts = std::map<std::string, const AssemblyPart*>;

template<class Range, class Value>
bool contains(const Range& range, const Value& value) {
    return std::find(range.begin(), range.end(), value) != range.end();
}

void require(bool condition) {
    if (!condition) throw std::invalid_argument("Check the circuit nodes, part identities and variant data.");
}

const std::string& other(const VariantTrace& edge, const std::string& node) {
    return edge.from == node ? edge.to : edge.from;
}

// Follow a free end to the first branch, fitted pad or circuit terminal.
void trace_stub(VariantCircuitRow& row, const Copper& copper, const Names& terminals,
                const std::string& ref, const std::string& pad) {
    if (terminals.contains(pad) || !copper.contains(pad) || copper.at(pad).size() != 1) return;
    VariantStub stub{ref, pad, pad, 0};
    const VariantTrace* edge = copper.at(pad).front();
    for (;;) {
        require(edge->length_um <= std::numeric_limits<std::int64_t>::max() - stub.length_um);
        stub.length_um += edge->length_um;
        stub.junction = other(*edge, stub.junction);
        const auto& next = copper.at(stub.junction);
        if (terminals.contains(stub.junction) || next.size() > 2) {
            row.open_stubs.push_back(stub);
            return;
        }
        if (next.size() == 1) return; // Both ends float.
        edge = next.front() == edge ? next.back() : next.front();
    }
}

using Graph = std::map<std::string, Names>;
using Nets = std::map<std::string, std::string>;

// Keep the physical edges for stub measurements. Use one node per conductor
// for all electrical checks on this board.
Nets conductors(const Copper& copper) {
    Nets nets;
    for (const auto& entry : copper) {
        const auto& root = entry.first;
        if (!nets.emplace(root, root).second) continue;
        std::vector<std::string> todo{root};
        while (!todo.empty()) {
            const auto node = todo.back();
            todo.pop_back();
            for (const auto* edge : copper.at(node)) {
                const auto& next = other(*edge, node);
                if (nets.emplace(next, root).second) todo.push_back(next);
            }
        }
    }
    return nets;
}

bool connected(const Graph& graph, const std::string& start, const std::string& end, Names seen) {
    std::vector<std::string> todo{start};
    while (!todo.empty()) {
        const auto node = todo.back();
        todo.pop_back();
        if (!graph.contains(node)) continue;
        for (const auto& next : graph.at(node)) {
            if (next == end) return true;
            if (seen.insert(next).second) todo.push_back(next);
        }
    }
    return false;
}

CircuitCondition check_circuit(const VariantCircuit& circuit, const Nets& nets,
                               const std::vector<VariantLink>& fitted) {
    auto net = [&](const std::string& node) -> const std::string& {
        auto it = nets.find(node);
        return it == nets.end() ? node : it->second;
    };
    Graph graph;
    std::size_t count = 0;
    for (const auto& link : fitted) {
        if (!contains(circuit.members, link.reference)) continue;
        ++count;
        graph[net(link.from)].insert(net(link.to));
        graph[net(link.to)].insert(net(link.from));
    }
    using C = CircuitCondition;
    if (circuit.function == VariantFunction::jumpers)
        return count > 1 ? C::jumper_conflict : C::intact;
    auto check_path = [&](const std::vector<std::string>& path) {
        Names stops;
        for (const auto& node : path)
            if (!stops.insert(net(node)).second) return C::shorted;
        // A leg must not go through another terminal of the same path.
        for (std::size_t i = 1; i < path.size(); ++i)
            if (!connected(graph, net(path[i - 1]), net(path[i]), stops)) return C::open;
        return C::intact;
    };
    const auto condition = check_path(circuit.path);
    if (condition != C::intact) return condition;
    if (circuit.function == VariantFunction::pass_fet) {
        if (!circuit.bias) return C::unknown_bias;
        const auto& bias = *circuit.bias;
        if (check_path(bias.gate_path) != C::intact) return C::unknown_bias;
        if (static_cast<std::int64_t>(bias.gate_min_mv) - bias.source_max_mv <= bias.threshold_max_mv)
            return C::insufficient_bias;
    }
    return C::intact;
}

} // namespace

std::vector<VariantCircuitRow> compare_variant_circuits(std::span<const AssemblyVariantReport> assemblies,
    std::span<const VariantTrace> copper, std::span<const VariantLink> links,
    std::span<const VariantCircuit> circuits) {
    require(!assemblies.empty());
    Copper edges;
    for (const auto& t : copper) {
        require(!t.from.empty() && !t.to.empty() && t.from != t.to && t.length_um > 0);
        edges[t.from].push_back(&t);
        edges[t.to].push_back(&t);
    }
    const auto nets = conductors(edges);
    Names references, functions, terminals, variants;
    for (const auto& link : links) {
        require(!link.reference.empty() && references.insert(link.reference).second &&
                !link.from.empty() && !link.to.empty() && link.from != link.to);
    }
    for (const auto& c : circuits) {
        require(!c.name.empty() && functions.insert(c.name).second && !c.members.empty());
        require(c.function == VariantFunction::jumpers || c.path.size() >= 2);
        Names members;
        for (const auto& ref : c.members) require(references.contains(ref) && members.insert(ref).second);
        terminals.insert(c.path.begin(), c.path.end());
        if (c.bias) {
            require(c.function == VariantFunction::pass_fet && c.bias->gate_path.size() != 1);
            terminals.insert(c.bias->gate_path.begin(), c.bias->gate_path.end());
        }
        require(!terminals.contains(""));
    }

    Parts base;
    std::vector<VariantCircuitRow> rows;
    for (const auto& assembly : assemblies) {
        require(variants.insert(assembly.variant).second && assembly.board_sha256 == assemblies.front().board_sha256);
        Parts parts;
        for (const auto& part : assembly.parts) {
            if (references.contains(part.reference)) require(parts.emplace(part.reference, &part).second);
        }
        require(parts.size() == references.size());
        if (rows.empty()) base = parts;
        VariantCircuitRow row;
        row.variant = assembly.variant;
        row.retained_copper.assign(copper.begin(), copper.end());
        Names stops = terminals, identities;
        for (const auto& link : links) {
            const auto& part = *parts.at(link.reference);
            require(!part.object_id.empty() && identities.insert(part.object_id).second && !part.dnp_source.empty() &&
                    part.object_id == base.at(link.reference)->object_id);
            if (part.dnp) continue;
            row.fitted_links.push_back(link);
            stops.insert(link.from);
            stops.insert(link.to);
        }
        for (const auto& link : links) {
            if (!parts.at(link.reference)->dnp) continue;
            trace_stub(row, edges, stops, link.reference, link.from);
            trace_stub(row, edges, stops, link.reference, link.to);
        }
        for (const auto& c : circuits) {
            const auto condition = check_circuit(c, nets, row.fitted_links);
            const bool changed = !rows.empty() && rows.front().cells[row.cells.size()].condition != condition;
            VariantCell cell{c.name, c.function, condition, changed, {}};
            for (const auto& ref : c.members) {
                const auto& part = *parts.at(ref);
                VariantFitDecision fit{ref, part.object_id, part.dnp_source, part.dnp, base.at(ref)->dnp, {}};
                for (const auto& stub : row.open_stubs)
                    if (stub.reference == ref) fit.stubs.push_back(stub);
                cell.decisions.push_back(std::move(fit));
            }
            row.cells.push_back(std::move(cell));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

namespace {

using Op = I2cOperation;

struct Device {
    int address = 0;
    bool enabled = false, reset = false;
    auto operator<=>(const Device&) const = default;
};

struct State {
    std::array<Device, 8> devices{};
    int channel = 0;
    auto operator<=>(const State&) const = default;
};

// One search node contains all reset cases. A command must work in each case.
using Cases = std::vector<State>;

bool valid_address(int address) {
    return address >= 0x08 && address <= 0x77;
}

int power_on(const I2cTarget& target, const I2cAddresses& strap) {
    const auto it = strap.find(target.reference);
    return it == strap.end() ? target.reset_address : it->second;
}

bool valid_channel(const I2cStartup& bus, int channel) {
    return channel == 0 || std::any_of(bus.targets.begin(), bus.targets.end(),
        [channel](const auto& t) { return t.channel == channel; });
}

I2cStop validate(const I2cStartup& bus) {
    constexpr auto invalid = I2cStop::invalid_input;
    if (bus.targets.empty() || bus.targets.size() > 8 || bus.resets.empty() || bus.straps.empty() ||
        (bus.mux_address && !valid_address(*bus.mux_address))) return invalid;
    Names refs, enables, resets;
    for (const auto& t : bus.targets) {
        if (t.reference.empty() || !refs.insert(t.reference).second || !valid_address(t.reset_address) ||
            !valid_address(t.final_address) || !std::all_of(t.writable.begin(), t.writable.end(), valid_address) ||
            t.channel < 0 || (t.channel && !bus.mux_address)) return invalid;
        if (!t.enable.empty()) enables.insert(t.enable);
        if (!t.reset.empty()) resets.insert(t.reset);
    }
    for (const auto& pin : enables)
        if (resets.contains(pin)) return invalid;
    for (const auto& strap : bus.straps)
        for (const auto& [ref, address] : strap)
            if (!refs.contains(ref) || !valid_address(address)) return invalid;
    for (const auto& r : bus.resets) {
        if (bus.mux_address && !r.mux_channel) return I2cStop::unknown_mux;
        if (r.mux_channel && (!bus.mux_address || !valid_channel(bus, *r.mux_channel))) return invalid;
        for (const auto& pin : r.enabled)
            if (!enables.contains(pin)) return invalid;
        for (const auto& pin : r.asserted)
            if (!resets.contains(pin)) return invalid;
        for (const auto& ref : r.brownout)
            if (!refs.contains(ref)) return invalid;
        for (const auto& [ref, address] : r.prior_addresses)
            if (!refs.contains(ref) || !valid_address(address)) return invalid;
    }
    return I2cStop::verified;
}

Cases initial(const I2cStartup& bus, const I2cAddresses& strap) {
    Cases cases;
    for (const auto& reset : bus.resets) {
        State state;
        if (bus.mux_address) state.channel = reset.mux_channel.value();
        for (std::size_t i = 0; i < bus.targets.size(); ++i) {
            const auto& t = bus.targets[i];
            auto& d = state.devices[i];
            d.enabled = t.enable.empty() || contains(reset.enabled, t.enable);
            d.reset = contains(reset.asserted, t.reset);
            d.address = power_on(t, strap);
            const bool lost = !d.enabled || d.reset || contains(reset.brownout, t.reference);
            if (reset.prior_addresses.contains(t.reference) && !(lost && t.volatile_address))
                d.address = reset.prior_addresses.at(t.reference);
        }
        cases.push_back(state);
    }
    return cases;
}

// The mux also listens on the main bus. Count it before any change to the channel.
bool unique(const I2cStartup& bus, const State& state, int address, int channel) {
    int count = bus.mux_address == address ? 1 : 0;
    for (std::size_t i = 0; i < bus.targets.size(); ++i) {
        const auto& d = state.devices[i];
        const int port = bus.targets[i].channel;
        if (d.enabled && !d.reset && d.address == address && (port == 0 || port == channel)) ++count;
    }
    return count == 1;
}

bool apply(const I2cStartup& bus, const I2cAddresses& strap, State& state, const I2cStep& step) {
    if (step.operation == Op::select) {
        if (!step.subject.empty() || bus.mux_address != step.address || !valid_channel(bus, step.value) ||
            !unique(bus, state, step.address, state.channel)) return false;
        state.channel = step.value;
        return true;
    }
    if (step.subject.empty()) return false;
    if (step.operation != Op::write &&
        (step.address != 0 || (step.value != 0 && step.value != 1))) return false;
    bool found = false;
    for (std::size_t i = 0; i < bus.targets.size(); ++i) {
        const auto& t = bus.targets[i];
        auto& d = state.devices[i];
        if (step.operation == Op::write && step.subject == t.reference) {
            if (!d.enabled || d.reset || (t.channel && t.channel != state.channel) ||
                d.address != step.address || !contains(t.writable, step.value) ||
                !unique(bus, state, step.address, state.channel)) return false;
            d.address = step.value;
            return true;
        }
        if (step.operation == Op::enable && step.subject == t.enable)
            d.enabled = step.value != 0;
        else if (step.operation == Op::reset && step.subject == t.reset)
            d.reset = step.value != 0;
        else if (step.operation != Op::brownout || step.subject != t.reference || step.value != 0)
            continue;
        if (t.volatile_address && (!d.enabled || d.reset || step.operation == Op::brownout))
            d.address = power_on(t, strap);
        found = true;
    }
    return found;
}

bool complete(const I2cStartup& bus, const Cases& cases) {
    for (const auto& state : cases) {
        for (std::size_t i = 0; i < bus.targets.size(); ++i) {
            const auto& t = bus.targets[i];
            const auto& d = state.devices[i];
            if (!d.enabled || d.reset || d.address != t.final_address ||
                !unique(bus, state, d.address, t.channel)) return false;
        }
    }
    return true;
}

std::vector<I2cStep> actions(const I2cStartup& bus, const State& state) {
    std::vector<I2cStep> steps;
    Names pins;
    std::set<int> channels;
    if (bus.mux_address) channels.insert(0);
    for (std::size_t i = 0; i < bus.targets.size(); ++i) {
        const auto& t = bus.targets[i];
        for (const auto& pin : {t.enable, t.reset}) {
            if (pin.empty() || !pins.insert(pin).second) continue;
            const auto op = pin == t.enable ? Op::enable : Op::reset;
            steps.push_back({op, pin, 0});
            steps.push_back({op, pin, 1});
        }
        if (t.channel) channels.insert(t.channel);
        for (int address : t.writable)
            steps.push_back({Op::write, t.reference, address, state.devices[i].address});
    }
    for (int channel : channels) steps.push_back({Op::select, {}, channel, *bus.mux_address});
    return steps;
}

} // namespace

I2cResult replay_i2c_startup(const I2cStartup& bus, const I2cAddresses& strap, std::span<const I2cStep> sequence) {
    I2cResult result;
    const auto status = validate(bus);
    if (status != I2cStop::verified) {
        result.stop = status;
        return result;
    }
    if (!contains(bus.straps, strap)) return result;
    auto cases = initial(bus, strap);
    result.stop = I2cStop::rejected;
    for (const auto& step : sequence)
        for (auto& state : cases)
            if (!apply(bus, strap, state, step)) return result;
    for (const auto& state : cases) {
        auto& addresses = result.addresses.emplace_back();
        for (std::size_t i = 0; i < bus.targets.size(); ++i)
            addresses.emplace(bus.targets[i].reference, state.devices[i].address);
    }
    if (complete(bus, cases)) {
        result.stop = I2cStop::verified;
        result.outcome = I2cOutcome::feasible;
        result.strap = strap;
        result.sequence.assign(sequence.begin(), sequence.end());
    }
    return result;
}

I2cResult solve_i2c_startup(const I2cStartup& bus, std::size_t expansion_budget) {
    I2cResult result;
    const auto status = validate(bus);
    if (status != I2cStop::verified) {
        result.stop = status;
        return result;
    }
    struct Node {
        std::size_t strap, parent;
        I2cStep step;
        const Cases* cases;
    };
    // Set elements keep their addresses when the queue grows.
    std::vector<std::set<Cases>> seen(bus.straps.size());
    std::vector<Node> queue;
    for (std::size_t s = 0; s < bus.straps.size(); ++s) {
        auto start = seen[s].insert(initial(bus, bus.straps[s])).first;
        queue.push_back({s, s, {}, &*start});
    }
    for (std::size_t head = 0; head < queue.size(); ++head) {
        if (result.expansions == expansion_budget) {
            result.stop = I2cStop::budget_exhausted;
            return result;
        }
        ++result.expansions;
        const auto node = queue[head];
        const auto& strap = bus.straps[node.strap];
        if (complete(bus, *node.cases)) {
            std::vector<I2cStep> sequence;
            for (auto n = head; n != queue[n].parent; n = queue[n].parent) sequence.push_back(queue[n].step);
            std::reverse(sequence.begin(), sequence.end());
            auto replay = replay_i2c_startup(bus, strap, sequence);
            replay.expansions = result.expansions;
            return replay;
        }
        for (const auto& step : actions(bus, node.cases->front())) {
            auto next = *node.cases;
            bool legal = true;
            for (auto& state : next) {
                if (!apply(bus, strap, state, step)) {
                    legal = false;
                    break;
                }
            }
            if (!legal) continue;
            auto [it, added] = seen[node.strap].insert(std::move(next));
            if (added) queue.push_back({node.strap, head, step, &*it});
        }
    }
    result.outcome = I2cOutcome::infeasible;
    result.stop = I2cStop::no_sequence;
    return result;
}

} // namespace kr
