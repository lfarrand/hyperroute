// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiboard_system_matcher.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::system_match {
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
using Route = std::vector<std::string>;
using Paths = std::map<std::pair<std::string, std::string>, Route>;

// Breadth first in declared bridge order. Local nets take the empty path.
Paths paths(const std::map<std::string, unsigned>& boards, const std::vector<Bridge>& bridges) {
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> graph;
    std::set<std::string> ids;
    for (const auto& [id, a, b, kind] : bridges) {
        require(!id.empty() && ids.insert(id).second && a != b && boards.contains(a) && boards.contains(b) &&
                    (kind == Kind::Connector || kind == Kind::Cable || kind == Kind::Flex),
                "invalid bridge");
        graph[a].emplace_back(b, id);
        graph[b].emplace_back(a, id);
    }
    Paths result;
    for (const auto& [src, area] : boards) {
        require(!src.empty() && area, "invalid board");
        std::vector<std::string> queue{src};
        result[{src, src}] = {};
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const auto here = queue[i];
            for (const auto& [next, id] : graph[here]) {
                if (result.contains({src, next})) continue;
                auto& route = result[{src, next}];
                route = result.at({src, here});
                route.push_back(id);
                queue.push_back(next);
            }
        }
    }
    return result;
}

std::vector<std::string> fields(std::string_view line) {
    std::vector<std::string> row(1);
    bool quoted = false, closed = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == ',' && !quoted) {
            row.emplace_back();
            closed = false;
        } else if (c == '"') {
            if (quoted && i + 1 < line.size() && line[i + 1] == '"') {
                row.back() += '"';
                ++i;
            } else {
                require(quoted || (!closed && row.back().empty()), "invalid CSV quote");
                closed = quoted;
                quoted = !quoted;
            }
        } else {
            require(!closed && c != '\r' && c != '\0', "invalid CSV field");
            row.back() += c;
        }
    }
    require(!quoted && row.size() == 3, "invalid CSV row");
    return row;
}
using Graph = std::map<Pin, std::vector<std::pair<Pin, std::size_t>>>;
Graph graph_of(const System& s) {
    Graph graph;
    for (std::size_t i = 0; i < s.connections.size(); ++i) {
        const auto& e = s.connections[i];
        graph[e.a].emplace_back(e.b, i);
        graph[e.b].emplace_back(e.a, i);
    }
    return graph;
}
} // namespace

Partition partition(const std::map<std::string, unsigned>& capacities, const std::vector<Block>& blocks,
                    const std::vector<Net>& nets, const std::vector<Bridge>& bridges, unsigned trials) {
    const auto routes = paths(capacities, bridges);
    require(!blocks.empty() && blocks.size() <= 512 && !capacities.empty() && trials, "invalid placement request");
    std::set<std::string> ids, names;
    for (const auto& block : blocks) {
        require(!block.id.empty() && ids.insert(block.id).second && block.area, "invalid block");
        for (const auto& b : block.allowed) require(capacities.contains(b), "unknown board");
    }
    for (const auto& n : nets)
        require(!n.id.empty() && names.insert(n.id).second && ids.contains(n.from) && ids.contains(n.to),
                "invalid net");
    auto free = capacities;
    Partition result;
    std::map<std::string, std::string> placed;
    std::size_t best = 0;
    auto visit = [&](auto&& self, std::size_t index) -> void {
        if (index == blocks.size()) {
            std::size_t cost = 0;
            std::map<std::string, Route> connections;
            for (const auto& net : nets) {
                auto it = routes.find({placed.at(net.from), placed.at(net.to)});
                if (it == routes.end()) return;
                cost += it->second.size();
                connections[net.id] = it->second;
            }
            if (result.board.empty() || cost < best) {
                result.board = placed;
                result.routes = std::move(connections);
                best = cost;
            }
            return;
        }
        const auto& [id, area, allowed] = blocks[index];
        for (auto& [board, left] : free) {
            if (area > left ||
                (!allowed.empty() && std::find(allowed.begin(), allowed.end(), board) == allowed.end()))
                continue;
            if (result.trials == trials) {
                result.truncated = true;
                return;
            }
            ++result.trials;
            placed[id] = board;
            left -= area;
            self(self, index + 1);
            left += area;
        }
    };
    visit(visit, 0);
    return result;
}

Assignments read_csv(std::string_view text) {
    Assignments pins;
    bool header = true;
    while (!text.empty()) {
        auto end = text.find('\n');
        auto line = text.substr(0, end);
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (header) {
            require(line == "connector,pin,signal", "expected connector,pin,signal");
            header = false;
            continue;
        }
        auto row = fields(line);
        unsigned n = 0;
        auto last = row[1].data() + row[1].size();
        auto [p, ec] = std::from_chars(row[1].data(), last, n);
        require(ec == std::errc{} && p == last && n && !row[0].empty() &&
                    pins.emplace(Pin{row[0], n}, row[2]).second,
                "invalid or duplicate pin");
    }
    require(!pins.empty(), "empty assignments");
    return pins;
}

std::vector<Issue> match(const System& s) {
    std::vector<Issue> issues;
    auto report = [&](Fault fault, const Pin& pin) { issues.push_back({fault, pin}); };
    auto known = [&](const Pin& p) {
        auto it = s.connectors.find(p.connector);
        if (it != s.connectors.end() && p.number && p.number <= it->second.count) return true;
        report(Fault::UnknownPin, p);
        return false;
    };
    require(!s.connectors.empty(), "empty system");
    for (const auto& [p, signal] : s.signals) known(p);
    std::map<Pin, unsigned> mates, runs;
    std::map<std::string, std::string> partners;
    auto bind = [&](const Pin& a, const Pin& b) {
        if (partners.emplace(a.connector, b.connector).first->second != b.connector) report(Fault::Topology, a);
    };
    for (const auto& [a, b, kind] : s.connections) {
        if (!known(a) || !known(b)) continue;
        const auto& x = s.connectors.at(a.connector);
        const auto& y = s.connectors.at(b.connector);
        if (s.signals.contains(a) && s.signals.contains(b) && s.signals.at(a) != s.signals.at(b))
            report(Fault::SignalMismatch, a);
        if (kind == Kind::Connector) {
            ++mates[a];
            ++mates[b];
            bind(a, b);
            bind(b, a);
            if (x.owner == y.owner || x.count != y.count) report(Fault::Topology, a);
            if (x.pin1_left != y.pin1_left || a.number != b.number) report(Fault::Reversed, a);
            if (x.gender == y.gender) report(Fault::GenderMismatch, a);
            if (x.positive_key == y.positive_key) report(Fault::KeyMismatch, a);
        } else {
            ++runs[a];
            ++runs[b];
            if (x.owner != y.owner || a.connector == b.connector ||
                (kind != Kind::Cable && kind != Kind::Trace && kind != Kind::Flex))
                report(Fault::Topology, a);
        }
    }
    auto graph = graph_of(s);
    std::set<Pin> reachable;
    std::vector<Pin> queue;
    for (const auto& [name, c] : s.connectors) {
        require(!name.empty() && !c.owner.empty() && c.count && c.count <= 65535, "invalid connector");
        for (unsigned i = 1; i <= c.count; ++i) {
            Pin p{name, i};
            if (!s.signals.contains(p) || s.signals.at(p).empty() || !mates[p] || (!c.terminal && !runs[p]))
                report(Fault::Floating, p);
            if (mates[p] > 1 || runs[p] > unsigned(!c.terminal)) report(Fault::Short, p);
            if (c.terminal) queue.push_back(p);
        }
    }
    // A closed ring can have the correct local degrees and still have no driver.
    for (std::size_t i = 0; i < queue.size(); ++i)
        if (reachable.insert(queue[i]).second)
            for (const auto& edge : graph[queue[i]]) queue.push_back(edge.first);
    for (const auto& [p, edges] : graph)
        if (!reachable.contains(p)) report(Fault::Floating, p);
    return issues;
}

Channel assemble(const System& s, Pin from, Pin to, const std::vector<pdn::Section>& models,
                 const pdn::Section& launch, const pdn::Section& receive, double ghz, const pdn::Budget& budget) {
    require(match(s).empty() && models.size() == s.connections.size() && ghz > 0 && std::isfinite(ghz) &&
                from != to && s.signals.contains(from) && s.signals.contains(to) &&
                s.connectors.at(from.connector).terminal && s.connectors.at(to.connector).terminal &&
                launch.kind == Kind::Trace && receive.kind == Kind::Trace,
            "invalid channel endpoints or topology");
    const auto graph = graph_of(s);
    Channel channel;
    channel.path.push_back(launch);
    auto here = from;
    std::set<Pin> visited;
    while (here != to) {
        visited.insert(here);
        const auto& edges = graph.at(here);
        auto it = std::find_if(edges.begin(), edges.end(),
                               [&](const auto& edge) { return !visited.contains(edge.first); });
        require(it != edges.end(), "disconnected endpoints");
        auto index = it->second;
        require(models[index].kind == s.connections[index].kind, "wrong channel model");
        channel.path.push_back(models[index]);
        here = it->first;
    }
    channel.path.push_back(receive);
    channel.trial = pdn::compare(budget, channel.path);
    const auto& t = channel.trial;
    auto& m = channel.measurement;
    m.name = s.signals.at(from);
    m.samples.push_back({ghz, t.loss_db, {}});
    m.signed_skew_ps = t.signed_skew_ps;
    m.impedance_ohm = budget.impedance_ohm - t.min_ohm > t.max_ohm - budget.impedance_ohm ? t.min_ohm : t.max_ohm;
    return channel;
}

Proposal::Proposal(const System& s, Pin a, Pin b) : before_(s), after_(s) {
    require(match(s).empty() && a.connector == b.connector && s.signals.contains(a) && s.signals.contains(b) &&
                s.signals.at(a) != s.signals.at(b),
            "invalid swap source");
    const auto graph = graph_of(s);
    auto component = [&](Pin start) {
        std::set<Pin> seen;
        std::vector<Pin> queue{start};
        std::multiset<std::string> ports;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (!seen.insert(queue[i]).second) continue;
            ports.insert(queue[i].connector);
            for (const auto& e : graph.at(queue[i])) queue.push_back(e.first);
        }
        return std::pair{seen, ports};
    };
    auto left = component(a), right = component(b);
    require(left.second == right.second, "different harness paths");
    for (const auto& p : left.first) after_.signals.at(p) = s.signals.at(b);
    for (const auto& p : right.first) after_.signals.at(p) = s.signals.at(a);
    for (const auto& [pin, name] : s.signals)
        if (name != after_.signals.at(pin)) edits_.push_back({pin, name, after_.signals.at(pin)});
}

bool Proposal::approve(System& s, const std::vector<Edit>& reviewed) const {
    if (reviewed != edits_ || s != before_) return false;
    auto copy = after_.signals;
    s.signals.swap(copy);
    return true;
}
bool Proposal::undo(System& s) const {
    if (s != after_) return false;
    auto copy = before_.signals;
    s.signals.swap(copy);
    return true;
}
} // namespace kr::system_match
