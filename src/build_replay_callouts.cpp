// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/build_replay_callouts.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::replay {
namespace {
// Length prefixes keep arbitrary IDs and rationale text unambiguous.
std::string field(const std::string &s) {
    return std::to_string(s.size()) + ":" + s;
}
std::string num(Nm v) {
    return std::to_string(v) + ",";
}
std::string rect(Rect b) {
    return num(b.x0) + num(b.y0) + num(b.x1) + num(b.y1);
}
std::string entity(const Entity &e) {
    return field(e.id) + field(e.net) + num(static_cast<int>(e.role)) + rect(e.box) + num(e.first_layer) +
           num(e.last_layer);
}
std::string links(const std::vector<Connection> &pairs) {
    auto out = num(pairs.size());
    for (const auto &p : pairs)
        out += field(p.first) + field(p.second) + field(p.net);
    return out;
}
std::string encode(const Decision &d) {
    auto out = num(static_cast<int>(d.kind)) + num(d.x_nm) + num(d.y_nm) + rect(d.region) +
               field(d.rationale) + field(d.actor) + field(d.phase) + num(d.put.size());
    for (const auto &e : d.put)
        out += entity(e);
    out += num(d.erase.size());
    for (const auto &id : d.erase)
        out += field(id);
    return out + links(d.require_connected) + (d.clearance_nm ? num(*d.clearance_nm) : "-");
}

// A difference fits in 3e9 nm and the sum of both squares in uint64_t.
constexpr Nm limit = 1'500'000'000;
bool valid(Rect r) {
    return r.x0 >= -limit && r.y0 >= -limit && r.x1 <= limit && r.y1 <= limit && r.x0 < r.x1 && r.y0 < r.y1;
}
std::uint64_t square(Nm n) {
    return std::uint64_t(n) * std::uint64_t(n);
}
std::uint64_t gap(Rect a, Rect b) {
    return square(std::max({Nm{}, a.x0 - b.x1, b.x0 - a.x1})) +
           square(std::max({Nm{}, a.y0 - b.y1, b.y0 - a.y1}));
}
struct Network {
    std::map<std::string, std::string> roots;
    std::string root(const std::string &id) {
        auto r = id;
        while (roots.at(r) != r)
            r = roots.at(r);
        roots.at(id) = r;
        return r;
    }
    bool connected(const Board &b, const Connection &c) {
        for (const auto *id : {&c.first, &c.second}) {
            auto it = b.entities.find(*id);
            if (it == b.entities.end() || it->second.role == Role::Body || it->second.net != c.net)
                return false;
        }
        return c.first != c.second && root(c.first) == root(c.second);
    }
};

Conflicts check(const Board &b, std::size_t i, Network &graph) {
    Conflicts errors;
    if (b.clearance_nm < 0 || b.clearance_nm > limit) errors.push_back({i, "invalid clearance", {}, {}});
    for (const auto &[id, e] : b.entities) {
        if (id.empty() || e.id != id || !valid(e.box) || e.first_layer < 0 || e.last_layer < e.first_layer ||
            (e.first_layer != e.last_layer && e.role != Role::Via) || e.role < Role::Pad ||
            e.role > Role::Body || (e.role != Role::Body && e.net.empty()))
            errors.push_back({i, "invalid entity", id, {}});
        graph.roots[id] = id;
    }
    if (!errors.empty()) return errors;
    for (const auto &[id, a] : b.entities) {
        for (auto it = b.entities.upper_bound(id); it != b.entities.end(); ++it) {
            const auto &other = it->second;
            if (a.last_layer < other.first_layer || other.last_layer < a.first_layer ||
                (a.role == Role::Body) != (other.role == Role::Body))
                continue;
            auto distance = gap(a.box, other.box);
            if (a.role != Role::Body && a.net == other.net) {
                if (distance == 0) graph.roots[graph.root(id)] = graph.root(other.id);
            } else if (distance == 0 || distance < square(b.clearance_nm)) {
                errors.push_back(
                    {i, "clearance", id, other.id, b.clearance_nm, std::sqrt(static_cast<double>(distance))});
            }
        }
    }
    for (const auto &c : b.required)
        if (!graph.connected(b, c)) errors.push_back({i, "open", c.first, c.second});
    return errors;
}

// Preserve every previously joined pad group even when the original producer
// omitted explicit connection requirements. Intermediate routing may be partial.
Conflicts preserve(const Board &old, const Board &next, Network &graph, std::size_t i) {
    Network prior;
    check(old, i, prior);
    std::map<std::string, std::string> first;
    std::map<std::string, std::set<std::string>> groups;
    std::set<std::string> joined;
    Conflicts errors;
    for (const auto &c : old.required)
        if (!graph.connected(next, c)) errors.push_back({i, "lost requirement", c.first, c.second});
    for (const auto &[id, e] : old.entities) {
        if (e.role != Role::Pad) continue;
        auto root = prior.root(id);
        groups[e.net].insert(root);
        auto [it, inserted] = first.emplace(root, id);
        if (inserted) continue;
        joined.insert(e.net);
        if (!graph.connected(next, {it->second, id, e.net}) ||
            next.entities.at(it->second).role != Role::Pad || next.entities.at(id).role != Role::Pad)
            errors.push_back({i, "lost connection", it->second, id});
    }
    // A new pad on a completed net must join that net too.
    for (const auto &[id, e] : next.entities) {
        if (e.role != Role::Pad || !joined.contains(e.net) || groups.at(e.net).size() != 1) continue;
        auto previous = old.entities.find(id);
        if (previous != old.entities.end() && previous->second.role == Role::Pad &&
            previous->second.net == e.net)
            continue;
        const auto &anchor = first.at(*groups.at(e.net).begin());
        if (!graph.connected(next, {anchor, id, e.net})) errors.push_back({i, "new open", anchor, id});
    }
    return errors;
}
} // namespace

std::string Board::bytes() const {
    auto out = num(clearance_nm) + num(entities.size());
    for (const auto &[id, e] : entities)
        out += field(id) + entity(e);
    return out + links(required);
}
Conflicts verify(const Board &b, std::size_t i) {
    Network graph;
    return check(b, i, graph);
}
std::string Callout::label() const {
    return "#" + std::to_string(number);
}

Timeline::Timeline(Board b) {
    if (!verify(b).empty()) throw std::invalid_argument("invalid initial board");
    auto hash = input_sha256(b.bytes());
    live_.push_back(std::make_shared<const Snapshot>(Snapshot{std::move(b), hash, hash, {}}));
}
Conflicts Timeline::append(Decision d) {
    return rebuild(size(), std::move(d));
}
Conflicts Timeline::revise(std::size_t index, Decision d) {
    if (index >= size()) throw std::out_of_range("decision index");
    return rebuild(index, std::move(d));
}
Conflicts Timeline::rebuild(std::size_t index, Decision replacement) {
    History trial(live_.begin(), live_.begin() + index + 1);
    const auto end = std::max(index + 1, size());
    for (auto i = index; i < end; ++i) {
        const auto &d = i == index ? replacement : live_[i + 1]->callout->decision;
        if (!valid(d.region) || d.actor.empty() || d.phase.empty() || d.rationale.empty() ||
            d.kind < Kind::PlacementBlock || d.kind > Kind::ConstraintUpdate)
            return {{i, "invalid callout", {}, {}}};
        Board next = trial.back()->board;
        std::set<std::string> changed;
        for (const auto &id : d.erase)
            if (!changed.insert(id).second || !next.entities.erase(id))
                return {{i, "missing entity", id, {}}};
        for (const auto &e : d.put) {
            if (!changed.insert(e.id).second) return {{i, "duplicate edit", e.id, {}}};
            next.entities[e.id] = e;
        }
        if (d.clearance_nm) next.clearance_nm = *d.clearance_nm;
        next.required.insert(next.required.end(), d.require_connected.begin(), d.require_connected.end());
        Network graph;
        auto errors = check(next, i, graph);
        if (!errors.empty()) return errors;
        const auto &original = live_[std::min(i + 1, size())]->board;
        errors = preserve(original, next, graph, i);
        if (!errors.empty()) return errors;
        auto hash = input_sha256(next.bytes());
        auto digest = input_sha256(trial.back()->timeline_sha256 + encode(d) + hash);
        trial.push_back(
            std::make_shared<const Snapshot>(Snapshot{std::move(next), hash, digest, Callout{i + 1, d}}));
    }
    commit(std::move(trial));
    return {};
}
void Timeline::apply(std::size_t count) {
    if (count > size()) throw std::out_of_range("snapshot index");
    if (count != size()) commit(History(live_.begin(), live_.begin() + count + 1));
}
void Timeline::commit(History h) {
    undo_.push_back(std::move(live_));
    live_ = std::move(h);
    redo_.clear();
}
bool Timeline::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(std::move(live_));
    live_ = std::move(undo_.back());
    undo_.pop_back();
    return true;
}
bool Timeline::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(std::move(live_));
    live_ = std::move(redo_.back());
    redo_.pop_back();
    return true;
}
} // namespace kr::replay
