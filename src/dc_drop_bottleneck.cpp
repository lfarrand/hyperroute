// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/dc_drop_bottleneck.hpp"

#include "kr/via_current.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace kr::dc_drop {
namespace {

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool nonnegative(double x) { return x >= 0 && std::isfinite(x); }

bool fills_current(const Network& net) {
    if (net.fills_stale) return false;
    const auto& check = net.fills;
    if (check && (!check->ok || check->has_stale_fills() || check->has_warnings())) return false;
    const bool pour = std::any_of(net.branches.begin(), net.branches.end(),
                                  [](const Branch& b) { return b.kind == Kind::Pour; });
    return !pour || (check && check->fills_checked > 0);
}

struct Conductor {
    double resistance;
    double amps_at_one_c;
};

std::optional<Conductor> conductor(const Network& net, const Branch& b) {
    if (b.from >= net.nodes.size() || b.to >= net.nodes.size() || b.from == b.to ||
        !positive(b.width_um) || !nonnegative(b.clearance_um)) return {};
    const auto& a = net.nodes[b.from];
    const auto& z = net.nodes[b.to];
    const auto& stack = net.stackup;
    const auto& mat = net.materials;
    double length = norm(a.position_um - z.position_um);
    double area_um2 = b.width_um * stack.layer_thickness_um[a.layer];
    double cooling = a.layer == 0 || a.layer == stack.num_layers() - 1
                         ? kIpc2152DefaultOuterCooling : kIpc2152DefaultInnerCooling;
    if (b.kind == Kind::Via) {
        if (length != 0 || a.layer == z.layer) return {};
        length = stackup_via_span_um(stack, a.layer, z.layer);
        area_um2 = 1e6 * ThermalDcMaterials::via_barrel_area_mm2(
            b.width_um, b.plating_um.value_or(mat.via_plating_um));
        cooling = kIpc2152DefaultInnerCooling *
                  std::sqrt(std::min(1.0, kDefaultBoardThicknessUm / length));
    } else if (a.layer != z.layer || b.plating_um || (b.kind != Kind::Trace && b.kind != Kind::Pour)) {
        return {};
    }

    if (!positive(area_um2)) return {};
    const double r = mat.copper_resistivity_at(mat.ambient_c) * 1e6 * length / area_um2;
    const double scale = kIpc2152UniversalK * cooling *
                         std::pow(area_um2 / (kUmPerMil * kUmPerMil), kIpc2152UniversalAreaExp);
    if (!positive(r) || !positive(scale)) return {};
    return Conductor{r, scale};
}

using Index = std::size_t;
using Adjacent = std::vector<std::vector<Index>>;

// A bridge separates its descendants from the supply. Use the parent edge
// index, not its endpoints, so a second parallel feed is a back edge.
struct Tree {
    std::vector<Index> order;
    std::vector<Index> parent, incoming;
    std::vector<bool> bridge;

    Tree(const Network& net, const Adjacent& adj, Index root)
        : parent(adj.size(), root), incoming(adj.size(), net.branches.size()), bridge(adj.size()) {
        std::vector<Index> seen(adj.size()), low(adj.size()), next(adj.size()), stack{root};
        Index time = 1;
        seen[root] = low[root] = time;
        while (!stack.empty()) {
            const Index i = stack.back();
            if (next[i] == adj[i].size()) {
                order.push_back(i);
                stack.pop_back();
                bridge[i] = low[i] > seen[parent[i]];
                low[parent[i]] = std::min(low[parent[i]], low[i]);
                continue;
            }
            const Index e = adj[i][next[i]++];
            if (e == incoming[i]) continue;
            const auto& b = net.branches[e];
            const Index j = b.from == i ? b.to : b.from;
            if (seen[j]) {
                low[i] = std::min(low[i], seen[j]);
                continue;
            }
            parent[j] = i;
            incoming[j] = e;
            seen[j] = low[j] = ++time;
            stack.push_back(j);
        }
    }
};

// Ground the supply in drop coordinates. Eliminate each other node by
// distributing its demand and adding g_ij*g_ik/sum(g_i) between neighbors.
// Retain each normalized row for back substitution. All sums are positive.
using Row = std::map<Index, double>;
bool nodal(std::vector<Row>& rows, const Tree& tree, std::vector<double>& drop) {
    const Index root = tree.order.back();
    for (Index i : tree.order) {
        if (i == root) break;
        double total = 0;
        for (auto [j, g] : rows[i]) total += g;
        if (!positive(total)) return false;
        for (auto it = rows[i].begin(); it != rows[i].end(); ++it) {
            auto& [j, g] = *it;
            rows[j].erase(i);
            g /= total;
            drop[j] += g * drop[i];
            for (auto other = std::next(it); other != rows[i].end(); ++other) {
                const double link = g * other->second;
                rows[j][other->first] += link;
                rows[other->first][j] += link;
            }
        }
        drop[i] /= total;
    }
    drop[root] = 0;
    for (auto it = tree.order.rbegin() + 1; it != tree.order.rend(); ++it) {
        for (auto [j, fraction] : rows[*it]) drop[*it] += fraction * drop[j];
        if (!nonnegative(drop[*it])) return false;
    }
    return true;
}

bool legal(const Network& net, const Branch& candidate) {
    const auto& a = net.nodes[candidate.from];
    const auto& z = net.nodes[candidate.to];
    const Shape trace = Shape::capsule(a.position_um, z.position_um, candidate.width_um / 2);
    for (const auto& ob : net.obstacles) {
        if (ob.layer < 0 || ob.layer >= net.stackup.num_layers()) return false;
        if (ob.layer != a.layer) continue;
        const double required = std::max(candidate.clearance_um, ob.clearance_um) + 10.0;
        if (!nonnegative(ob.clearance_um) || !(dist_shape_shape(trace, ob.shape) >= required)) return false;
    }
    // A new same-net contact would require a new extraction. The endpoints
    // already account for adjacent segments. The host checks the pour mesh.
    for (const auto& b : net.branches) {
        if (b.kind != Kind::Trace || b.from == candidate.from || b.to == candidate.from ||
            b.from == candidate.to || b.to == candidate.to) continue;
        const auto& start = net.nodes[b.from];
        const auto& end = net.nodes[b.to];
        if (start.layer == a.layer &&
            dist_shape_shape(trace, Shape::capsule(start.position_um, end.position_um, b.width_um / 2))
                <= kZeroGap) return false;
    }
    if (net.approve_edit) return net.approve_edit(candidate);
    return !net.fills || (net.fills->zones_checked == 0 && net.fills->fills_checked == 0);
}

}  // namespace

Result solve(const Network& net, const std::string& supply, const Case& selected) {
    Result out;
    out.supply = supply;
    out.case_name = selected.name;
    if (!fills_current(net)) {
        out.status = Status::StaleFill;
        return out;
    }
    const auto& s = net.stackup;
    if (!std::isfinite(selected.supply_v) || selected.name.empty() || selected.loads.empty() ||
        !std::isfinite(net.materials.ambient_c) || !std::isfinite(net.materials.copper_alpha_per_c) ||
        s.dielectric_um.size() + 1 != s.layer_thickness_um.size() ||
        !std::all_of(s.layer_thickness_um.begin(), s.layer_thickness_um.end(), positive) ||
        !std::all_of(s.dielectric_um.begin(), s.dielectric_um.end(), nonnegative)) return out;

    const Index n = net.nodes.size();
    std::map<std::string, Index> ids;
    for (Index i = 0; i < n; ++i) {
        const auto& p = net.nodes[i];
        if (p.layer < 0 || p.layer >= s.num_layers() || p.id.empty() || !ids.emplace(p.id, i).second ||
            !std::isfinite(p.position_um.x) || !std::isfinite(p.position_um.y)) return out;
    }
    if (!ids.contains(supply)) return out;
    const Index root = ids.at(supply);
    std::vector<double> demand(n);
    std::set<std::string> terminals;
    for (const auto& load : selected.loads) {
        if (!ids.contains(load.terminal) || load.terminal == supply ||
            !terminals.insert(load.terminal).second) return out;
        if (!load.current_a) out.unknown_loads.push_back(load.terminal);
        else if (!nonnegative(*load.current_a)) return out;
        else demand[ids.at(load.terminal)] = *load.current_a;
    }
    if (!out.unknown_loads.empty()) {
        out.status = Status::UnknownCurrent;
        return out;
    }

    Adjacent adj(n);
    std::vector<Row> rows(n);
    std::vector<Conductor> parts;
    std::set<std::string> copper;
    for (const auto& b : net.branches) {
        const auto part = conductor(net, b);
        if (!part || b.id.empty() || !copper.insert(b.id).second) return out;
        adj[b.from].push_back(parts.size());
        adj[b.to].push_back(parts.size());
        parts.push_back(*part);
        rows[b.from][b.to] += 1 / part->resistance;
        rows[b.to][b.from] += 1 / part->resistance;
    }
    const Tree tree(net, adj, root);
    if (tree.order.size() != n) {
        out.status = Status::Disconnected;
        return out;
    }
    out.status = Status::NumericalFailure;
    auto drop = demand;
    if (!nodal(rows, tree, drop)) return out;
    std::vector<BranchResult> branches;
    for (Index e = 0; e < parts.size(); ++e) {
        const auto& b = net.branches[e];
        const double dv = drop[b.to] - drop[b.from];
        const double amps = dv / parts[e].resistance;
        const double rise = std::pow(std::abs(amps) / parts[e].amps_at_one_c, 1 / kIpc2152UniversalDeltaTExp);
        if (!nonnegative(rise) || !std::isfinite(1000 * dv)) return out;
        demand[b.from] += amps;
        demand[b.to] -= amps;
        branches.push_back({b, parts[e].resistance, amps, 1000 * dv, rise});
    }
    // Reject a lost current split in an ill-conditioned network.
    for (Index i = 0; i < n; ++i) {
        if (i != root && !(std::abs(demand[i]) <= 1e-8)) return out;
    }

    std::vector<std::optional<Index>> worst(n);
    for (auto it = tree.order.rbegin() + 1; it != tree.order.rend(); ++it) {
        const Index i = *it, e = tree.incoming[i];
        worst[i] = worst[tree.parent[i]];
        const double prior = worst[i] ? std::abs(branches[*worst[i]].drop_mv) : 0;
        if (tree.bridge[i] && std::abs(branches[e].drop_mv) > prior) worst[i] = e;
    }
    for (const auto& load : selected.loads) {
        const Index i = ids.at(load.terminal);
        LoadResult row{load, selected.supply_v - drop[i], 1000 * drop[i], {}};
        if (worst[i]) row.bottleneck = branches[*worst[i]].copper.id;
        out.loads.push_back(std::move(row));
    }
    std::sort(out.loads.begin(), out.loads.end(), [](const LoadResult& a, const LoadResult& b) {
        if (a.drop_mv != b.drop_mv) return a.drop_mv > b.drop_mv;
        return a.load.terminal < b.load.terminal;
    });
    out.branches = std::move(branches);
    out.status = Status::Solved;
    return out;
}

Editor::Editor(Network network, const std::string& supply, Case selected)
    : network_(std::move(network)), selected_(std::move(selected)), result_(solve(network_, supply, selected_)) {}

const Preview* Editor::preview(std::string trace_id, double width_um) {
    pending_.reset();
    if (result_.status != Status::Solved || !positive(width_um)) return nullptr;
    Network trial = network_;
    for (Index i = 0; i < trial.branches.size(); ++i) {
        auto& b = trial.branches[i];
        if (b.id != trace_id) continue;
        if (b.kind != Kind::Trace || width_um <= b.width_um) return nullptr;
        b.width_um = width_um;
        if (!legal(trial, b)) return nullptr;
        Preview proposal{solve(trial, result_.supply, selected_), {}};
        if (proposal.after.status != Status::Solved) return nullptr;
        std::map<std::string, double> before;
        for (const auto& row : result_.loads) before.emplace(row.load.terminal, row.voltage_v);
        for (const auto& row : proposal.after.loads) {
            const double old = before.at(row.load.terminal);
            proposal.changes.push_back({row.load.terminal, old, row.voltage_v, (row.voltage_v - old) * 1000});
        }
        pending_.emplace(Edit{i, width_um, std::move(proposal)});
        return &pending_->preview;
    }
    return nullptr;
}

void Editor::exchange(Edit& edit) {
    std::swap(network_.branches[edit.index].width_um, edit.width_um);
    std::swap(result_, edit.preview.after);
}

bool Editor::accept() {
    if (!pending_) return false;
    Branch candidate = network_.branches[pending_->index];
    candidate.width_um = pending_->width_um;
    if (!legal(network_, candidate)) {
        pending_.reset();
        return false;
    }
    undo_ = std::move(pending_);
    pending_.reset();
    exchange(*undo_);
    return true;
}

bool Editor::undo() {
    pending_.reset();
    if (!undo_) return false;
    exchange(*undo_);
    undo_.reset();
    return true;
}

void Editor::invalidate_fills() {
    network_.fills_stale = true;
    pending_.reset();
    undo_.reset();
    result_ = solve(network_, result_.supply, selected_);
}

}  // namespace kr::dc_drop
