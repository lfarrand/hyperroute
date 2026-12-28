// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/drc_refill_repair.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>

namespace kr::refill {
namespace {
using Ids = std::set<std::string>;
using Index = std::map<std::string, const Copper*>;
using Node = std::tuple<std::string, std::string, Point>;
using Graph = std::map<Node, Ids>;

Node node(const Copper& c, int end) {
    return {c.net, end ? c.end_layer : c.layer, end ? c.b : c.a};
}

long long distance(Point p, Point q) {
    return std::max(std::abs(static_cast<long long>(p.x) - q.x),
                    std::abs(static_cast<long long>(p.y) - q.y));
}

std::string match(const Index& index, const Finding& finding, Ids& cut) {
    bool found = false;
    for (const Hit& h : finding) {
        const auto it = index.find(h.id);
        if (it == index.end()) return "Unknown object ID " + h.id;
        const auto& c = *it->second;
        // The KiCad JSON report rounds the position to four decimal places in mm.
        if (h.net != c.net || (h.layer != c.layer && h.layer != c.end_layer) ||
            std::min(distance(h.position, c.a), distance(h.position, c.b)) > 50)
            return "The object geometry or net changed for " + h.id;
        if (c.movable) {
            cut.insert(h.id);
            found = true;
        }
    }
    return found ? "" : "The finding has no movable copper";
}

struct Branch {
    Ids cut, loose;
    std::set<Node> ends;
    std::vector<Point> pads;
};

// Follow only nodes that lost a connection. Stop at pads, zones, taps and fixed copper.
Branch prune(const Index& index, Graph graph, const std::set<Node>& anchors, const Ids& seeds) {
    Branch branch;
    Ids pending = seeds;
    while (!pending.empty()) {
        auto id = *pending.begin();
        pending.erase(pending.begin());
        if (!branch.cut.insert(id).second) continue;
        const auto& c = *index.at(id);
        for (int end : {0, 1}) {
            auto n = node(c, end);
            auto& others = graph.at(n);
            others.erase(id);
            if (others.size() == 1 && !anchors.contains(n) && index.at(*others.begin())->movable)
                pending.insert(*others.begin());
        }
    }
    for (const auto& id : branch.cut) {
        const auto& c = *index.at(id);
        for (int end : {0, 1}) {
            const auto n = node(c, end);
            if (anchors.contains(n) || !graph.at(n).empty()) branch.ends.insert(n);
            if (c.pads & (1 << end)) branch.pads.push_back(std::get<2>(n));
        }
    }
    // Discard a tail if it no longer leads to a terminal. Never start at
    // a loose end on a different branch of the same net.
    Graph chain;
    for (const auto& id : branch.cut)
        for (int end : {0, 1}) chain[node(*index.at(id), end)].insert(id);
    std::vector<Node> leaves;
    for (const auto& [n, ids] : chain)
        if (ids.size() == 1 && !branch.ends.contains(n)) leaves.push_back(n);
    while (!leaves.empty()) {
        const auto n = leaves.back();
        leaves.pop_back();
        if (chain.at(n).empty()) continue;
        auto id = *chain.at(n).begin();
        branch.loose.insert(id);
        for (int end : {0, 1}) {
            auto other = node(*index.at(id), end);
            auto& ids = chain.at(other);
            ids.erase(id);
            if (ids.size() == 1 && !branch.ends.contains(other)) leaves.push_back(other);
        }
    }
    return branch;
}

// Compare the physical state. A new UUID or a reversed segment is not a new route.
auto state(const Tracks& tracks) {
    std::vector<std::tuple<Node, Node, int, int>> key;
    for (const auto& c : tracks) {
        auto a = node(c, 0), b = node(c, 1);
        if (b < a) std::swap(a, b);
        key.emplace_back(a, b, c.width, c.drill);
    }
    std::sort(key.begin(), key.end());
    return key;
}

bool near_pad(Point p, const Branch& branch, int radius) {
    return std::any_of(branch.pads.begin(), branch.pads.end(),
                       [&](Point pad) { return distance(p, pad) <= radius; });
}

// Move the cut chain as a unit. The second window starts at the open pads.
// A stub must use the width of a track. A via cannot supply a track width.
Tracks detour(const Index& index, const Branch& branch, Point delta, int window) {
    Tracks out;
    for (const auto& [id, ptr] : index) {
        const auto& c = *ptr;
        if (!branch.cut.contains(id)) {
            out.push_back(c);
            continue;
        }
        if (branch.loose.contains(id)) continue;
        Copper moved = c;
        moved.a = {c.a.x + delta.x, c.a.y + delta.y};
        moved.b = {c.b.x + delta.x, c.b.y + delta.y};
        for (int end : {0, 1}) {
            if (!branch.ends.contains(node(c, end))) continue;
            Point old = end ? c.b : c.a;
            Point& pos = end ? moved.b : moved.a;
            if (c.drill) return {};
            if (window == 2 && (c.pads & (1 << end)) && !(c.pads & (1 << (1 - end)))) {
                pos = old;
            } else {
                Copper stub = c;
                stub.source = c.id;
                stub.id += end ? "/end" : "/start";
                stub.a = old;
                stub.b = pos;
                out.push_back(stub);
            }
        }
        if (moved.drill || moved.a != moved.b) out.push_back(moved);
    }
    return out;
}
}  // namespace

Report repair(Tracks& target, const std::vector<Finding>& findings, Limits limits,
              const std::function<Check(const Tracks&, int)>& check) {
    Report report;
    auto stop = [&](std::string reason) {
        report.reasons.push_back(std::move(reason));
        return report;
    };
    if (limits.rounds < 2 || limits.rounds > 64 || limits.radius < 2 || limits.radius > 10000000 ||
        limits.nets < 1 || limits.nets > 32 || limits.expansions < 1 || limits.expansions > 100000)
        return stop("Invalid repair limits");
    Index index;
    Graph graph;
    std::set<Node> anchors;
    for (const auto& c : target) {
        if (c.id.empty() || !index.emplace(c.id, &c).second) return stop("Ambiguous object ID " + c.id);
        if (c.movable && (c.net.empty() || c.width <= 0 || distance(c.a, {}) > 2100000000 ||
                          distance(c.b, {}) > 2100000000))
            return stop("Invalid copper " + c.id);
        for (int end : {0, 1}) {
            graph[node(c, end)].insert(c.id);
            if ((c.anchors | c.pads) & (1 << end)) anchors.insert(node(c, end));
        }
    }
    Ids seeds, nets;
    for (const auto& finding : findings) {
        auto reason = match(index, finding, seeds);
        if (!reason.empty()) return stop(reason);
    }
    if (seeds.empty()) return stop("No new finding");
    for (const auto& id : seeds) nets.insert(index.at(id)->net);
    if (static_cast<int>(nets.size()) > limits.nets) return stop("Net limit");
    std::set<decltype(state(target))> seen{state(target)};
    auto branch = prune(index, graph, anchors, seeds);
    Ids blockers;
    const int first = limits.rounds / 2;
    for (int i = 0; i < limits.rounds; ++i) {
        const int window = i < first ? 1 : 2;
        if (i == first) {
            if (branch.pads.empty()) return stop("No open pad in the second window");
            seeds.insert(blockers.begin(), blockers.end());
            branch = prune(index, graph, anchors, seeds);
            for (const auto& id : branch.cut) {
                const auto& c = *index.at(id);
                if (!near_pad(c.a, branch, limits.radius) || !near_pad(c.b, branch, limits.radius))
                    return stop("The branch is outside the pad window");
            }
        }
        if (branch.cut.size() > static_cast<size_t>(limits.expansions - report.expansions))
            return stop("Expansion limit");
        report.expansions += static_cast<int>(branch.cut.size());
        const int step = i < first ? i : i - first;
        const int offset = (step % 2 ? -1 : 1) * static_cast<int>(
            static_cast<long long>(limits.radius) * (1 + step / 2 + (window == 2 ? (first + 1) / 2 : 0)) /
            ((first + 1) / 2 + (limits.rounds - first + 1) / 2));
        const auto& ref = *index.at(*seeds.begin());
        const bool horizontal = std::abs(1LL * ref.a.x - ref.b.x) >= std::abs(1LL * ref.a.y - ref.b.y);
        auto trial = detour(index, branch, horizontal ? Point{0, offset} : Point{offset, 0}, window);
        if (trial.empty() && branch.loose.size() != target.size())
            return stop("A via has no track at its anchor");
        if (window == 2) {
            for (const auto& c : trial)
                if (branch.cut.contains(c.source.empty() ? c.id : c.source) &&
                    (!near_pad(c.a, branch, limits.radius) || !near_pad(c.b, branch, limits.radius)))
                    return stop("The trial is outside the pad window");
        }
        if (!seen.insert(state(trial)).second) return stop("Repeated copper state");
        auto result = check(trial, window);
        if (result.rejection.empty()) {
            target.swap(trial);
            report.accepted = true;
            return report;
        }
        report.reasons.push_back(result.rejection);
        if (window == 1) {
            for (const auto& finding : result.blockers) {
                Ids hits;
                if (auto reason = match(index, finding, hits); !reason.empty()) return stop(reason);
                for (const auto& id : hits) {
                    const auto& c = *index.at(id);
                    if (nets.contains(c.net) && near_pad(c.a, branch, limits.radius) &&
                        near_pad(c.b, branch, limits.radius)) blockers.insert(id);
                }
            }
        }
    }
    return stop("Round limit");
}
}  // namespace kr::refill
