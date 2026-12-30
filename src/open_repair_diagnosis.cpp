// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/open_repair_diagnosis.hpp"

#include <algorithm>
#include <stdexcept>

namespace kr {
namespace {
using Nets = std::vector<RepairConnection>;
using Indices = std::vector<std::size_t>;

struct Window {
    Nets nets;
    std::vector<std::vector<int>> edges;
    std::vector<int> fixed; // -2 obstacle, -1 free, otherwise pad owner

    explicit Window(const RepairBoard& board) : nets(board.nets), edges(board.sites.size()) {
        auto check = [&](int v) {
            if (v < 0 || static_cast<std::size_t>(v) >= edges.size())
                throw std::invalid_argument("repair site out of bounds");
        };
        for (auto s : board.sites) fixed.push_back(s.fixed ? -2 : -1);
        for (auto [a,b] : board.links) {
            check(a);
            check(b);
            edges[a].push_back(b);
            edges[b].push_back(a);
        }
        for (auto& e : edges) std::sort(e.begin(), e.end());
        std::sort(nets.begin(), nets.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        int previous = -1;
        for (const auto& n : nets) {
            check(n.source);
            check(n.target);
            if (n.id <= previous || fixed[n.source] != -1 || fixed[n.target] != -1 || n.source == n.target)
                throw std::invalid_argument("duplicate net or invalid repair terminals");
            previous = fixed[n.source] = fixed[n.target] = n.id;
        }
        if (!clean(nets)) throw std::invalid_argument("invalid incumbent copper");
    }

    bool clean(const Nets& trial) const {
        auto owners = fixed;
        for (const auto& n : trial) {
            if (n.path.empty()) continue;
            if (n.path.front() != n.source || n.path.back() != n.target) return false;
            int last = -1;
            for (int v : n.path) {
                if (v < 0 || static_cast<std::size_t>(v) >= edges.size() ||
                    (owners[v] != -1 && owners[v] != n.id) ||
                    (last >= 0 && !std::binary_search(edges[last].begin(), edges[last].end(), v))) return false;
                owners[v] = -2; // also reject loops
                last = v;
            }
        }
        return true;
    }
};

struct Trial {
    const Window& w;
    OpenDiagnosis& report;
    std::uint64_t budget;
    std::size_t open;
    bool exhausted = false;

    bool spend() {
        if (report.work == budget) exhausted = true;
        else ++report.work;
        return !exhausted;
    }

    // One unit per attempt and per popped site. A failed search returns
    // the occupied boundary, in net order, for the next ejection.
    bool route(Nets& copy, std::size_t index, Indices* boundary = nullptr) {
        if (!spend()) return false;
        auto& n = copy[index];
        auto owners = w.fixed;
        for (const auto& other : copy)
            for (int v : other.path) owners[v] = other.id;
        std::vector<int> parent(owners.size(), -1), queue{n.source};
        parent[n.source] = n.source;
        std::vector<int> blockers;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (!spend()) return false;
            ++report.expansions;
            const int v = queue[i];
            if (v == n.target) {
                for (int p = v; p != n.source; p = parent[p]) n.path.push_back(p);
                n.path.push_back(n.source);
                std::reverse(n.path.begin(), n.path.end());
                return true;
            }
            for (int u : w.edges[v]) {
                if (parent[u] != -1) continue;
                if (owners[u] == -1 || owners[u] == n.id) {
                    parent[u] = v;
                    queue.push_back(u);
                } else if (boundary && w.fixed[u] == -1) {
                    blockers.push_back(owners[u]);
                }
            }
        }
        if (boundary) {
            std::sort(blockers.begin(), blockers.end());
            for (std::size_t i = 0; i < copy.size(); ++i)
                if (!copy[i].locked && std::binary_search(blockers.begin(), blockers.end(), copy[i].id))
                    boundary->push_back(i);
        }
        return false;
    }

    bool accept(const Nets& copy, Indices lifted) {
        if (copy[open].path.empty() || !w.clean(copy)) return false;
        std::sort(lifted.begin(), lifted.end());
        RepairWitness proof{report.open_id, lifted.size(), true, {}, {copy[open]}};
        for (auto i : lifted) {
            if (copy[i].path.empty()) return false;
            proof.restored.push_back(copy[i].id);
            proof.replacements.push_back(copy[i]);
        }
        report.witness = std::move(proof);
        report.verdict = DiagnosisVerdict::Witnessed;
        return true;
    }

    // Protect every installed route and every pending lift. A new
    // displacement must be on the frontier of the current failed search.
    bool chain(Nets copy, Indices pending, Indices lifted, std::size_t depth) {
        while (!pending.empty()) {
            Indices blockers;
            ++report.chain_trials;
            if (route(copy, pending.back(), &blockers)) {
                pending.pop_back();
                continue;
            }
            for (auto i : blockers) {
                if (i == open || std::find(lifted.begin(), lifted.end(), i) != lifted.end()) {
                    ++report.cycles_prevented;
                    continue;
                }
                if (exhausted || lifted.size() == depth) continue;
                auto next = copy;
                next[i].path.clear();
                auto todo = pending;
                todo.insert(todo.begin(), i);
                lifted.push_back(i);
                if (chain(std::move(next), std::move(todo), lifted, depth)) return true;
                lifted.pop_back();
            }
            return false;
        }
        return accept(copy, lifted);
    }

    // Lift together, then try every insertion order, including open last.
    // These are shortest-path trials, not a proof over all possible routes.
    bool joint(const Indices& movable, Indices& lifted, std::size_t start, std::size_t depth) {
        if (lifted.size() < depth) {
            for (std::size_t i = start; i + depth - lifted.size() <= movable.size(); ++i) {
                if (!spend()) return false;
                lifted.push_back(movable[i]);
                if (joint(movable, lifted, i + 1, depth)) return true;
                lifted.pop_back();
            }
            return false;
        }
        auto order = lifted;
        order.push_back(open);
        std::sort(order.begin(), order.end());
        do {
            ++report.joint_trials;
            auto copy = w.nets;
            for (auto i : lifted) copy[i].path.clear();
            bool ok = true;
            for (auto i : order) {
                if (!route(copy, i)) {
                    ok = false;
                    break;
                }
            }
            if (ok && accept(copy, lifted)) return true;
        } while (!exhausted && std::next_permutation(order.begin(), order.end()));
        return false;
    }
};
}  // namespace

std::vector<OpenDiagnosis> diagnose_opens(const RepairBoard& board, RepairDiagnosisOptions options) {
    if (options.radius < 0 || options.max_depth > 64)
        throw std::invalid_argument("invalid repair radius or depth (maximum 64)");
    const Window w(board);
    std::vector<OpenDiagnosis> out;
    for (std::size_t k = 0; k < w.nets.size(); ++k) {
        const auto& n = w.nets[k];
        if (!n.path.empty()) continue;
        auto& d = out.emplace_back();
        d.open_id = n.id;
        Trial trial{w, d, options.work_budget, k};
        const auto a = board.sites[n.source], b = board.sites[n.target];
        const std::int64_t radius = options.radius;
        auto within = [&](int v, RepairSite s, RepairSite t) {
            const auto p = board.sites[v];
            return p.x >= std::min(s.x,t.x) - radius && p.x <= std::max(s.x,t.x) + radius &&
                   p.y >= std::min(s.y,t.y) - radius && p.y <= std::max(s.y,t.y) + radius;
        };
        Indices movable, locked, pass, near, distant, all;
        for (std::size_t i = 0; i < w.nets.size(); ++i) {
            const auto& m = w.nets[i];
            if (m.path.empty()) continue;
            all.push_back(i);
            if (m.locked) {
                locked.push_back(i);
                continue;
            }
            movable.push_back(i);
            bool local = false, terminal = false;
            for (int v : m.path) {
                if (v == m.source || v == m.target) continue;
                local |= within(v, a, b);
                terminal |= within(v, a, a) || within(v, b, b);
            }
            if (terminal) pass.push_back(i);
            (local ? near : distant).push_back(i);
        }
        auto probe = [&](RepairProbe kind, const Indices& removed) {
            if (trial.exhausted) return;
            auto copy = w.nets;
            ProbeResult result{kind, {}};
            for (auto i : removed) {
                copy[i].path.clear();
                result.removed.push_back(copy[i].id);
            }
            const auto before = d.expansions;
            result.closed = trial.route(copy, k);
            result.expansions = d.expansions - before;
            result.exhausted = trial.exhausted;
            d.probes.push_back(std::move(result));
            if (kind == RepairProbe::BudgetOnlyProbe && !copy[k].path.empty()) trial.accept(copy, {});
        };
        probe(RepairProbe::BudgetOnlyProbe, {});
        probe(RepairProbe::LockedIncumbentProbe, locked);
        probe(RepairProbe::NearEndpointPassThroughProbe, pass);
        probe(RepairProbe::AllNearCopperProbe, near);
        probe(RepairProbe::DistantCopperProbe, distant);
        probe(RepairProbe::BareFixedControlProbe, all);
        if (d.witness) continue;
        if (!trial.exhausted && !d.probes.back().closed) {
            d.verdict = DiagnosisVerdict::FixedEnclosure;
            continue;
        }
        for (std::size_t depth = 1; !trial.exhausted && depth <= std::min(options.max_depth, movable.size()); ++depth) {
            Indices lifted;
            if (trial.chain(w.nets, {k}, {}, depth) || trial.joint(movable, lifted, 0, depth)) break;
        }
        if (trial.exhausted) d.verdict = DiagnosisVerdict::InconclusiveBudgetExhausted;
    }
    return out;
}

bool replay_repair_witness(const RepairBoard& board, const RepairWitness& proof) {
    const Window w(board);
    if (!proof.witnessed_upper_bound || proof.first_successful_depth != proof.restored.size() ||
        proof.replacements.size() != proof.restored.size() + 1) return false;
    auto copy = w.nets;
    for (std::size_t i = 0; i < proof.replacements.size(); ++i) {
        const auto& n = proof.replacements[i];
        if (n.id != (i ? proof.restored[i-1] : proof.open_id) || n.path.empty() ||
            (i > 1 && proof.restored[i-2] >= n.id) || (i && n.id == proof.open_id)) return false;
        auto it = std::find_if(copy.begin(), copy.end(), [&](const auto& m) { return n.id == m.id; });
        if (it == copy.end() || it->source != n.source || it->target != n.target ||
            it->locked != n.locked || (i && it->locked) || it->path.empty() != (i == 0)) return false;
        it->path = n.path;
    }
    return w.clean(copy);
}

}  // namespace kr
