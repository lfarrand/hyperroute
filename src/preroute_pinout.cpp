// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/preroute_pinout.hpp"

#include "existing.hpp"
#include "kr/copper_connected.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <future>
#include <iterator>
#include <set>
#include <stdexcept>

namespace kr::preroute {
namespace {
void require(bool valid) {
    if (!valid) throw std::invalid_argument("Invalid pre-route pinout input");
}

// Match the inward rounding of item 847. At an interval end the projected
// distance d is the integer part of the half chord. Test both squares.
void name_edges(Xray& out, const cuts::Layout& layout, const std::vector<std::string>& names) {
    using cuts::Nm;
    const auto& cut = *out.audit.tightest;
    const auto a = cut.cut.a, b = cut.cut.b;
    const bool vertical = a.x == b.x, diagonal = !vertical && a.y != b.y;
    const Nm slope = (a.x < b.x) == (a.y < b.y) ? 1 : -1;
    auto along = [&](Point p) { return diagonal ? p.x + slope * p.y : vertical ? p.y : p.x; };
    auto across = [&](Point p) { return diagonal ? p.y - slope * p.x : vertical ? p.x : p.y; };
    for (Index i = 0; i < layout.features.size(); ++i) {
        const auto& f = layout.features[i];
        if (f.kind != cuts::Kind::Pad) continue;
        const Nm offset = std::abs(across(f.p) - across(a));
        if (offset >= 2 * f.radius) continue;
        const Nm square = (diagonal ? 2 : 1) * f.radius * f.radius - offset * offset;
        if (square <= 0) continue;
        const Nm centre = along(f.p);
        for (const auto& [layer, intervals] : cut.intervals) {
            if (!(layer & f.layers)) continue;
            auto next = std::lower_bound(intervals.begin(), intervals.end(), centre,
                                         [](auto interval, Nm x) { return interval.first < x; });
            auto match = [&](Nm end) {
                const Nm d = std::abs(end - centre);
                if (d < 2 * f.radius && d * d <= square && square < (d + 1) * (d + 1))
                    out.edge_pins[layer][end].push_back(names[i]);
            };
            if (next != intervals.end()) match(next->first);
            if (next != intervals.begin()) match(std::prev(next)->second);
        }
    }
}
} // namespace

Xray xray(const cuts::Layout& layout, const std::vector<std::string>& names, const cuts::Options& options) {
    require(names.size() == layout.features.size() &&
            std::set<std::string>(names.begin(), names.end()).size() == names.size());
    require(std::none_of(names.begin(), names.end(), [](const auto& name) { return name.empty(); }));
    Xray out;
    out.audit = cuts::audit_cuts(layout, options);
    for (const auto& p : out.audit.overfull) out.pinch_pins.emplace_back(names[p.a], names[p.b]);
    if (!out.audit.tightest) return out;
    const auto& cut = *out.audit.tightest;
    name_edges(out, layout, names);
    out.missing_tracks = std::max<cuts::Nm>(0, -cut.slack);
    for (int net : cut.obligated) {
        PinDemand pins{net, {}, {}};
        for (Index i = 0; i < layout.features.size(); ++i) {
            const auto& f = layout.features[i];
            if (f.net != net || f.kind != cuts::Kind::Pad) continue;
            auto& side = exact::orientation(cut.cut.a, cut.cut.b, f.p) > 0 ? pins.left : pins.right;
            side.push_back(names[i]);
        }
        out.demand.push_back(std::move(pins));
    }
    return out;
}

std::vector<Ranking> rank_poses(const cuts::Layout& layout, const std::vector<std::pair<Index, Index>>& ratsnest,
                                std::vector<Part> parts) {
    require(parts.size() <= 3 && cuts::detail::validate(layout) == cuts::Status::Ok);
    const auto& pins = layout.features;
    std::vector<Point> points;
    for (const auto& pin : pins) points.push_back(pin.p);
    auto pad = [&](Index i) { return i < pins.size() && pins[i].kind == cuts::Kind::Pad; };
    for (auto [a, b] : ratsnest) require(a != b && pad(a) && pad(b) && pins[a].net > 0 && pins[a].net == pins[b].net);
    std::set<Index> assigned;
    for (auto& part : parts) {
        auto c = part.centroid;
        constexpr cuts::Nm limit = 1'000'000'000;
        require(c.x >= -limit && c.x <= limit && c.y >= -limit && c.y <= limit);
        require(!part.pins.empty() && !part.allowed.empty());
        for (Index i : part.pins) require(pad(i) && assigned.insert(i).second);
        for (Pose p : part.allowed) require(p.degrees >= 0 && p.degrees < 360 && p.degrees % 90 == 0);
        std::sort(part.allowed.begin(), part.allowed.end());
        require(std::adjacent_find(part.allowed.begin(), part.allowed.end()) == part.allowed.end());
    }

    std::vector<Ranking> results;
    std::vector<Pose> poses;
    auto visit = [&](auto& self) -> void {
        if (poses.size() == parts.size()) {
            Index count = 0;
            for (Index i = 0; i < ratsnest.size(); ++i) {
                auto [a, b] = ratsnest[i];
                for (Index j = 0; j < i; ++j) {
                    auto [c, d] = ratsnest[j];
                    if (pins[a].net != pins[c].net &&
                        exact::crossing(points[a], points[b], points[c], points[d]) == exact::Crossing::Cross)
                        ++count;
                }
            }
            results.push_back({count, poses});
            return;
        }
        const auto& part = parts[poses.size()];
        const auto c = part.centroid;
        for (Pose p : part.allowed) {
            // Start each pose from the source coordinates. The centroid stays fixed.
            for (Index i : part.pins) {
                Point v{pins[i].p.x - c.x, pins[i].p.y - c.y};
                if (p.flip) v.x = -v.x;
                for (int a = 0; a < p.degrees; a += 90) v = {-v.y, v.x};
                points[i] = {c.x + v.x, c.y + v.y};
            }
            poses.push_back(p);
            self(self);
            poses.pop_back();
        }
    };
    visit(visit);
    std::sort(results.begin(), results.end());
    return results;
}

std::optional<Strip> certify(Scope scope, const std::vector<Index>& opposite) {
    if (scope != Scope::EmptyStrip) return std::nullopt;
    Strip result;
    const Index n = opposite.size();
    std::vector<Index> previous(n, n);
    std::vector<bool> seen(n);
    // Chain tails decrease from left to right. Append to the first smaller tail.
    // The tail immediately to its left gives a longer decreasing witness.
    for (Index i = 0; i < n; ++i) {
        const Index pin = opposite[i];
        if (pin >= n || seen[pin]) return std::nullopt;
        seen[pin] = true;
        auto& chains = result.chains;
        auto it = std::lower_bound(chains.begin(), chains.end(), pin,
                                   [&](const auto& chain, Index p) { return opposite[chain.back()] > p; });
        if (it != chains.begin()) previous[i] = std::prev(it)->back();
        if (it == chains.end())
            chains.push_back({i});
        else
            it->push_back(i);
    }
    if (n) {
        for (Index i = result.chains.back().back(); i != n; i = previous[i]) result.decreasing.push_back(i);
        std::reverse(result.decreasing.begin(), result.decreasing.end());
    }
    return result;
}

bool locks_intact(const Board& source, const LockGroup& expected, const Witness& w) {
    const Board& b = w.board;
    const auto& r = w.route;
    auto removed = [](auto flag) { return flag != 0; };
    if (std::any_of(r.fixed_wire_removed.begin(), r.fixed_wire_removed.end(), removed) ||
        std::any_of(r.fixed_via_removed.begin(), r.fixed_via_removed.end(), removed) ||
        !r.fixed_wire_kept_parts.empty() || b.fixed_wires.size() != expected.wires.size() ||
        b.fixed_vias.size() != expected.vias.size())
        return false;

    // Compare double values by bit pattern. Do not compare object padding.
    auto bits = [](double d) { return std::bit_cast<std::uint64_t>(d); };
    auto same = [&](Vec2 a, Vec2 c) { return bits(a.x) == bits(c.x) && bits(a.y) == bits(c.y); };
    for (Index i = 0; i < expected.wires.size(); ++i) {
        if (expected.wires[i] >= source.fixed_wires.size()) return false;
        const auto& a = source.fixed_wires[expected.wires[i]];
        const auto& c = b.fixed_wires[i];
        if (a.net != c.net || a.layer != c.layer || bits(a.width) != bits(c.width) || a.locked != c.locked ||
            !std::equal(a.pts.begin(), a.pts.end(), c.pts.begin(), c.pts.end(), same))
            return false;
    }
    for (Index i = 0; i < expected.vias.size(); ++i) {
        if (expected.vias[i] >= source.fixed_vias.size()) return false;
        const auto& a = source.fixed_vias[expected.vias[i]];
        const auto& c = b.fixed_vias[i];
        if (a.net != c.net || a.padstack != c.padstack || !same(a.pos, c.pos) || a.kind != c.kind ||
            a.layer_from != c.layer_from || a.layer_to != c.layer_to || a.locked != c.locked)
            return false;
    }
    return true;
}

namespace {
struct Selection {
    std::vector<unsigned> wire, via;
};

Selection validate(const Board& b, const std::vector<Pinout>& alternatives, const std::vector<LockGroup>& groups) {
    require(alternatives.size() >= 2 && alternatives.size() <= 4 && groups.size() <= 6);
    require(!b.layers.empty() && !b.boundaries.empty() && !b.pads.empty() && !b.nets.empty());
    Pinout source;
    for (const auto& p : b.pads) {
        require(p.net >= -1 && p.net < static_cast<int>(b.nets.size()) && !p.copper.empty());
        source.push_back(p.net);
    }
    std::vector<bool> listed(b.pads.size());
    for (Index i = 0; i < b.nets.size(); ++i)
        for (int id : b.nets[i].pads) {
            require(id >= 0 && static_cast<Index>(id) < source.size() && !listed[id] &&
                    source[id] == static_cast<int>(i));
            listed[id] = true;
        }
    for (Index i = 0; i < source.size(); ++i) require(listed[i] == (source[i] >= 0));
    std::sort(source.begin(), source.end());
    for (Index i = 0; i < alternatives.size(); ++i) {
        auto pins = alternatives[i];
        std::sort(pins.begin(), pins.end());
        require(pins == source);
        for (Index j = 0; j < i; ++j) require(alternatives[i] != alternatives[j]);
    }

    Selection selection;
    selection.wire.resize(b.fixed_wires.size());
    selection.via.resize(b.fixed_vias.size());
    unsigned bit = 1u << groups.size();
    for (const auto& group : groups) {
        bit >>= 1;
        require(!group.wires.empty() || !group.vias.empty());
        auto mark = [&](const auto& ids, auto& bits) {
            for (Index id : ids) {
                require(id < bits.size() && !bits[id]);
                bits[id] = bit;
            }
        };
        mark(group.wires, selection.wire);
        mark(group.vias, selection.via);
    }
    for (const auto& w : b.fixed_wires)
        require(w.net >= 0 && w.net < static_cast<int>(b.nets.size()) && w.layer >= 0 &&
                w.layer < static_cast<int>(b.layers.size()) && w.width > 0 && w.pts.size() >= 2);
    for (const auto& v : b.fixed_vias)
        require(v.net >= 0 && v.net < static_cast<int>(b.nets.size()) && v.padstack >= 0 &&
                v.padstack < static_cast<int>(b.vias.size()));
    return selection;
}

LockGroup retained(const Board& source, const Selection& selection, unsigned mask) {
    LockGroup keep;
    auto collect = [&](auto& ids, const auto& items, const auto& bits) {
        for (Index i = 0; i < items.size(); ++i)
            if (items[i].locked || (mask & bits[i])) ids.push_back(i);
    };
    collect(keep.wires, source.fixed_wires, selection.wire);
    collect(keep.vias, source.fixed_vias, selection.via);
    return keep;
}

Board prepare(const Board& source, const Pinout& pins, const LockGroup& keep) {
    Board b = source;
    for (auto& net : b.nets) net.pads.clear();
    for (Index i = 0; i < pins.size(); ++i) {
        b.pads[i].net = pins[i];
        if (pins[i] >= 0) b.nets[pins[i]].pads.push_back(static_cast<int>(i));
    }
    // Copy whole records in source order. Do not snap, split or change their lock flags.
    b.fixed_wires.clear();
    b.fixed_vias.clear();
    for (Index i : keep.wires) b.fixed_wires.push_back(source.fixed_wires[i]);
    for (Index i : keep.vias) b.fixed_vias.push_back(source.fixed_vias[i]);
    return b;
}

// The route verifier omits static-to-static tests. Check pad pairs and submit
// the retained copper as tracks and vias on a copy with no other copper.
bool conflict(Board b) {
    RouterOptions rules;
    rules.clearance_margin_um = 0;
    for (Index i = 0; i < b.pads.size(); ++i) {
        const auto& a = b.pads[i];
        for (Index j = 0; j < i; ++j) {
            const auto& other = b.pads[j];
            if (a.net == other.net) continue;
            double gap = std::max(detail::net_clearance(b, a.net, rules), detail::net_clearance(b, other.net, rules));
            for (const auto& x : a.copper)
                for (const auto& y : other.copper)
                    if ((x.layer == y.layer || x.layer < 0 || y.layer < 0) &&
                        (shapes_connect(x.shape, y.shape) || dist_shape_shape(x.shape, y.shape) < gap))
                        return true;
        }
    }
    RouteResult fixed;
    fixed.nets.resize(b.nets.size());
    for (const auto& w : b.fixed_wires) fixed.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : b.fixed_vias) fixed.nets[v.net].vias.push_back({v.padstack, v.pos});
    b.fixed_wires.clear();
    b.fixed_vias.clear();
    return !verify_routes(b, fixed, rules).empty();
}

// Check that a kept stub or an isolated via did not become redundant when the
// router found a different path. Remove lock flags only on this diagnostic copy.
bool anchored(Board b, const RouteResult& r) {
    for (auto& w : b.fixed_wires) w.locked = false;
    for (auto& v : b.fixed_vias) v.locked = false;
    for (Index i = 0; i < r.nets.size(); ++i) {
        for (const auto& w : r.nets[i].wires) b.fixed_wires.push_back({static_cast<int>(i), w.layer, w.width, w.pts});
        for (const auto& v : r.nets[i].vias) b.fixed_vias.push_back({static_cast<int>(i), v.padstack, v.pos});
    }
    auto graph = detail::analyse_existing(b, {}, std::vector<std::uint8_t>(b.nets.size(), 1));
    auto removed = [](auto reason) { return reason != detail::Removal::Kept; };
    return std::none_of(graph.seg_removed.begin(), graph.seg_removed.end(), removed) &&
           std::none_of(graph.via_removed.begin(), graph.via_removed.end(), removed);
}

bool route_trial(Witness& witness, long long limit) {
    const Board& b = witness.board;
    RouterOptions rules;
    rules.threads = 1;
    rules.max_expansions = limit;
    rules.incremental = 1;
    auto& r = witness.route;
    r = route_board(b, rules);
    if (r.stopped_early || r.pass_budget_stopped || r.expansions >= limit || r.nets.size() != b.nets.size() ||
        r.connections_off_board || r.connections_routed != r.connections || !r.existing_violations.empty() ||
        !verify_routes(b, r, rules).empty())
        return false;
    for (Index i = 0; i < b.nets.size(); ++i)
        if (!copper_connected(b, r, static_cast<int>(i), true)) return false;
    return anchored(b, r);
}
} // namespace

Survival replay(const Board& source, const std::vector<Pinout>& alternatives, const std::vector<LockGroup>& groups,
                Budget budget) {
    require(budget.workers >= 1 && budget.workers <= 4);
    auto selection = validate(source, alternatives, groups);
    Survival out;
    if (budget.expansions <= 0 || source.connections_not_attempted || !source.pins_not_found.empty() ||
        !source.pad_clearances.empty() || !source.planes.empty())
        return out;
    for (const auto& v : source.fixed_vias)
        if (v.layer_from != -1 || v.layer_to != -1 || v.kind != ViaKind::Through) return out;

    // The first group has the highest bit. Test subsets in descending priority.
    const unsigned end = 1u << groups.size();
    try {
        for (unsigned code = end; code > 0; --code) {
            const unsigned mask = code - 1;
            auto keep = retained(source, selection, mask);
            std::vector<Witness> trials;
            for (const auto& pins : alternatives) {
                if (out.trials == budget.trials) return out;
                ++out.trials;
                auto b = prepare(source, pins, keep);
                if (conflict(b)) break;
                trials.push_back({std::move(b), {}});
            }
            if (trials.size() != alternatives.size()) continue;
            // Count work in input order. Each search has its own expansion limit.
            for (Index first = 0; first < trials.size(); first += budget.workers) {
                const Index last = std::min(trials.size(), first + budget.workers);
                std::vector<std::future<bool>> pending;
                for (Index i = first + 1; i < last; ++i)
                    pending.push_back(
                        std::async(std::launch::async, route_trial, std::ref(trials[i]), budget.expansions));
                if (!route_trial(trials[first], budget.expansions)) return out;
                for (auto& job : pending)
                    if (!job.get()) return out;
            }
            for (const auto& trial : trials)
                if (!locks_intact(source, keep, trial)) return out;
            for (Index i = 0; i < groups.size(); ++i)
                if (mask & (end >> (i + 1))) out.accepted.push_back(i);
            out.witnesses = std::move(trials);
            out.state = State::Verified;
            return out;
        }
    } catch (const std::exception&) {
        return {State::Unknown, out.trials, {}, {}};
    }
    out.state = State::Conflict;
    return out;
}
} // namespace kr::preroute
