// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiboard_system_matcher.hpp"
#include "kr/input_sha256.hpp"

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
bool terminal(const System& s, const Pin& p) {
    return s.connectors.at(p.connector).terminal || s.terminals.contains(p);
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
    for (const auto& p : s.terminals) known(p);
    auto pending = s.conductors;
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
            if (kind == Kind::Cable || kind == Kind::Flex) {
                const auto& [first, last] = std::minmax(a, b);
                if (s.conductors.empty()) {
                    if (first.number != last.number) report(Fault::Wiring, first);
                } else {
                    auto it = pending.find(first);
                    if (it == pending.end() || it->second != last)
                        report(Fault::Wiring, first);
                    else
                        pending.erase(it);
                }
            }
            ++runs[a];
            ++runs[b];
            if (x.owner != y.owner || a.connector == b.connector ||
                (kind != Kind::Cable && kind != Kind::Trace && kind != Kind::Flex))
                report(Fault::Topology, a);
        }
    }
    for (const auto& [p, other] : pending) report(Fault::Wiring, p);
    auto graph = graph_of(s);
    std::set<Pin> reachable;
    std::vector<Pin> queue;
    for (const auto& [name, c] : s.connectors) {
        require(!name.empty() && !c.owner.empty() && c.count && c.count <= 65535, "invalid connector");
        if (!c.required.empty() && c.required.size() != c.count) report(Fault::Topology, {name, 0});
        std::set<std::string> assigned;
        for (unsigned i = 1; i <= c.count; ++i) {
            Pin p{name, i};
            const bool end = terminal(s, p);
            const auto signal = s.signals.find(p);
            if (signal == s.signals.end() || signal->second.empty() || !mates[p] || (!end && !runs[p]))
                report(Fault::Floating, p);
            if (!c.required.empty() && signal != s.signals.end() &&
                (!c.required.contains(signal->second) || !assigned.insert(signal->second).second))
                report(Fault::SignalMismatch, p);
            if (mates[p] > 1 || runs[p] > unsigned(!end)) report(Fault::Short, p);
            if (end) queue.push_back(p);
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

void assign_csv(System& system, std::string_view text) {
    auto candidate = system;
    candidate.signals = read_csv(text);
    require(match(candidate).empty(), "invalid pin assignment");
    auto inventory = [](const Assignments& signals) {
        std::multiset<std::pair<std::string, std::string>> result;
        for (const auto& [pin, net] : signals) result.emplace(pin.connector, net);
        return result;
    };
    require(system.signals.empty() || inventory(system.signals) == inventory(candidate.signals),
            "changed interface signals");
    system.signals.swap(candidate.signals);
}

Design synthesize(const std::map<std::string, unsigned>& capacities, const std::vector<Block>& blocks,
                  const std::vector<Net>& nets, const std::vector<Bridge>& bridges, unsigned trials) {
    Design design{partition(capacities, blocks, nets, bridges, trials), nets, {}};
    const auto& placement = design.placement;
    require(!placement.board.empty(), "no feasible partition");
    auto& s = design.system;
    std::map<std::string, std::vector<std::string>> lanes;
    for (const auto& [net, route] : placement.routes)
        for (const auto& id : route) lanes[id].push_back(net);

    // Index each end by bridge and logical net. The same net can have
    // different pin numbers at the two headers of a pass-through board.
    std::map<std::pair<std::string, std::string>, std::pair<Pin, Pin>> ends;
    for (const auto& link : bridges) {
        const auto& names = lanes[link.id];
        if (names.empty()) continue;
        require(names.size() <= 65535, "too many bridge pins");
        const auto count = static_cast<unsigned>(names.size());
        auto header = [&](const char* suffix, const std::string& owner, Gender gender) {
            auto name = link.id + suffix;
            s.connectors[name] = {owner, count, gender, true, gender == Gender::Plug, false,
                                  {names.begin(), names.end()}};
            for (unsigned n = 1; n <= count; ++n) s.signals[{name, n}] = names[n - 1];
            return name;
        };
        auto a = header("/A", link.from, Gender::Plug);
        auto b = header("/B", link.to, Gender::Socket);
        std::string left, right;
        if (link.kind != Kind::Connector) {
            require(!capacities.contains(link.id), "bridge owner collides with board");
            left = header("/L", link.id, Gender::Socket);
            right = header("/R", link.id, Gender::Plug);
        }
        for (unsigned n = 1; n <= count; ++n) {
            Pin first{a, n}, last{b, n};
            ends[{link.id, names[n - 1]}] = {first, last};
            if (link.kind == Kind::Connector) {
                s.connections.push_back({first, last, Kind::Connector});
            } else {
                Pin l{left, n}, r{right, n};
                s.connections.push_back({first, l, Kind::Connector});
                s.connections.push_back({l, r, link.kind});
                s.connections.push_back({r, last, Kind::Connector});
                s.conductors.emplace(l, r);
            }
        }
    }
    std::sort(design.nets.begin(), design.nets.end(), [](const Net& a, const Net& b) { return a.id < b.id; });
    for (const auto& net : design.nets) {
        auto board = placement.board.at(net.from);
        Pin previous{};
        for (const auto& id : placement.routes.at(net.id)) {
            auto [entry, exit] = ends.at({id, net.id});
            if (s.connectors.at(entry.connector).owner != board) std::swap(entry, exit);
            if (previous.connector.empty())
                s.terminals.insert(entry);
            else
                s.connections.push_back({previous, entry, Kind::Trace});
            previous = exit;
            board = s.connectors.at(exit.connector).owner;
        }
        if (!previous.connector.empty()) s.terminals.insert(previous);
    }
    require(s.connectors.empty() || match(s).empty(), "invalid synthesized interface");
    return design;
}

Manifest manifest(const Design& design) {
    const auto& s = design.system;
    const bool local = std::all_of(design.placement.routes.begin(), design.placement.routes.end(),
                                   [](const auto& entry) { return entry.second.empty(); });
    require(local ? s == System{} : match(s).empty(), "invalid interface");
    // Length prefixes keep arbitrary identifiers distinct. Sort the records
    // so the order of physical links cannot change the digest.
    std::vector<std::string> rows;
    auto field = [](const std::string& v) { return std::to_string(v.size()) + ":" + v; };
    auto pin = [&](const Pin& p) { return field(p.connector) + field(std::to_string(p.number)); };
    for (const auto& [block, board] : design.placement.board) rows.push_back("B" + field(block) + field(board));
    for (const auto& net : design.nets) {
        auto row = "N" + field(net.id) + field(net.from) + field(net.to);
        for (const auto& id : design.placement.routes.at(net.id)) row += field(id);
        rows.push_back(std::move(row));
    }
    for (const auto& [id, c] : s.connectors) {
        rows.push_back("C" + field(id) + field(c.owner) + field(std::to_string(c.count)) +
                       (c.gender == Gender::Plug ? "P" : "S") + (c.pin1_left ? "L" : "R") +
                       (c.positive_key ? "+" : "-") + (c.terminal ? "T" : "I"));
        for (const auto& net : c.required) rows.push_back("R" + field(id) + field(net));
    }
    for (const auto& [p, net] : s.signals)
        rows.push_back("P" + pin(p) + field(net) + (s.terminals.contains(p) ? "T" : "I"));
    for (const auto& [a, b] : s.conductors) rows.push_back("W" + pin(a) + pin(b));
    for (const auto& [a, b, kind] : s.connections)
        rows.push_back("E" + field(std::to_string(static_cast<int>(kind))) +
                       pin(std::min(a, b)) + pin(std::max(a, b)));
    std::sort(rows.begin(), rows.end());
    std::string bytes = "kr.system.1\n";
    for (const auto& row : rows) bytes += field(row) + "\n";
    return {bytes, input_sha256(bytes)};
}

Channel assemble_extracted(const System& s, Pin from, Pin to, const Extraction& models,
                           const std::vector<pdn::Section>& launch, const std::vector<pdn::Section>& receive,
                           double ghz, const pdn::Budget& budget) {
    require(match(s).empty() && ghz > 0 && std::isfinite(ghz) && from != to &&
                s.signals.contains(from) && s.signals.contains(to) && terminal(s, from) && terminal(s, to),
            "invalid channel endpoints or topology");
    const auto graph = graph_of(s);
    Channel channel;
    auto append = [&](const Pin& a, const Pin& b, Kind kind, const std::vector<pdn::Section>& sections,
                      bool reverse = false) {
        require(!sections.empty(), "missing extracted sections");
        for (std::size_t i = 0; i < sections.size(); ++i) {
            const auto& section = sections[reverse ? sections.size() - 1 - i : i];
            require(section.kind == kind || (kind == Kind::Trace && section.kind == Kind::Via),
                    "wrong channel model");
            channel.path.push_back(section);
            channel.contacts.emplace_back(a, b);
        }
    };
    append({}, from, Kind::Trace, launch);
    auto here = from;
    std::set<Pin> visited;
    while (here != to) {
        visited.insert(here);
        const auto& edges = graph.at(here);
        auto it = std::find_if(edges.begin(), edges.end(),
                               [&](const auto& edge) { return !visited.contains(edge.first); });
        require(it != edges.end(), "disconnected endpoints");
        const auto& [next, index] = *it;
        auto fwd = models.find({here, next}), rev = models.find({next, here});
        require((fwd == models.end()) != (rev == models.end()), "missing or ambiguous channel model");
        bool reverse = fwd == models.end();
        append(here, next, s.connections[index].kind, (reverse ? rev : fwd)->second, reverse);
        here = next;
    }
    append(to, {}, Kind::Trace, receive);
    channel.trial = pdn::compare(budget, channel.path);
    const auto& t = channel.trial;
    auto& m = channel.measurement;
    m.name = s.signals.at(from);
    m.samples.push_back({ghz, t.loss_db, {}});
    m.signed_skew_ps = t.signed_skew_ps;
    m.impedance_ohm = budget.impedance_ohm - t.min_ohm > t.max_ohm - budget.impedance_ohm ? t.min_ohm : t.max_ohm;
    return channel;
}

Channel assemble(const System& s, Pin from, Pin to, const std::vector<pdn::Section>& models,
                 const pdn::Section& launch, const pdn::Section& receive, double ghz, const pdn::Budget& budget) {
    require(models.size() == s.connections.size() && launch.kind == Kind::Trace && receive.kind == Kind::Trace,
            "invalid model count or terminal");
    Extraction extraction;
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& edge = s.connections[i];
        require(models[i].kind == edge.kind, "wrong channel model");
        extraction[{edge.a, edge.b}] = {models[i]};
    }
    return assemble_extracted(s, from, to, extraction, {launch}, {receive}, ghz, budget);
}

ReachReport check_reach(const Channel& channel, std::string_view port_section, EyeBudget port,
                        EyeBudget far_end, double launch_jitter_ps,
                        const std::map<std::string, double>& jitter_ps) {
    require(channel.measurement.samples.size() == 1 && channel.path.size() == channel.contacts.size() &&
                channel.path.size() == jitter_ps.size(), "incomplete channel evidence");
    const auto& sample = channel.measurement.samples.front();
    ReachModel model{false, 2000 * sample.ghz, launch_jitter_ps, port, far_end, {}, {}};
    bool downstream = false;
    double loss = 0, delay = 0;
    std::set<std::string> seen;
    for (const auto& section : channel.path) {
        auto it = jitter_ps.find(section.id);
        require(it != jitter_ps.end() && seen.insert(section.id).second && std::isfinite(it->second) &&
                    it->second >= 0 && std::isfinite(section.loss_db) && section.loss_db >= 0 &&
                    std::isfinite(section.delay_ps) && section.delay_ps >= 0, "invalid section evidence");
        loss += section.loss_db;
        delay += section.delay_ps;
        if (downstream) {
            // Item 801 has one passive span after the port. Keep all its
            // individual sections in the channel, including receiver traces.
            model.cable.fixed_db += section.loss_db;
            model.cable.jitter_ps += it->second;
        } else {
            model.ordered_parts.emplace_back(LossSpan{0, 0, section.loss_db, it->second, false, section.id});
            downstream = section.id == port_section;
        }
    }
    require(downstream && sample.insertion_db == loss && loss == channel.trial.loss_db &&
                delay == channel.trial.delay_ps, "missing port or inconsistent channel totals");
    return kr::audit_reach(model);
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
