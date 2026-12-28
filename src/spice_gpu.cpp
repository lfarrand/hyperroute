// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "spice_gpu_internal.hpp"
#include "kr/pex_extract.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace kr::spice {
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
void check(bool ok, const char* message) {
    if (!ok) throw Failure(SpiceRefusal::Solver, message);
}

struct Entry {
    double g = 0, c = 0, l = 0;
};
using Graph = std::vector<std::map<Index, Entry>>;

// Minimum degree with exact degree updates. Keep the removed edges as the symbolic
// factor pattern. Vertices of one level have no dependencies on each other.
Indices eliminate(Graph& graph) {
    const Index n = static_cast<Index>(graph.size());
    Indices rank(n, n), degree(n);
    std::set<std::pair<Index, Index>> queue;
    for (Index i = 0; i < n; ++i) {
        degree[i] = static_cast<Index>(graph[i].size() - 1);
        queue.emplace(degree[i], i);
    }
    Index r = 0;
    while (!queue.empty()) {
        // Batch independent low-degree pivots. Breaking a chain at alternate
        // nodes avoids serializing an entire trace into one dispatch per node.
        const Index limit = queue.begin()->first + 1;
        Indices batch;
        for (auto [cost, i] : queue) {
            if (cost > limit) break;
            const bool adjacent = std::any_of(graph[i].begin(), graph[i].end(), [&](const auto& edge) {
                return rank[edge.first] >= r && rank[edge.first] < n;
            });
            if (!adjacent) {
                rank[i] = r + static_cast<Index>(batch.size());
                batch.push_back(i);
            }
        }
        for (Index i : batch) {
            queue.erase({degree[i], i});
            Indices active;
            for (const auto& edge : graph[i])
                if (rank[edge.first] == n) active.push_back(edge.first);
            for (Index j : active) {
                queue.erase({degree[j], j});
                --degree[j];
                for (Index k : active)
                    if (graph[j].try_emplace(k).second) ++degree[j];
                queue.emplace(degree[j], j);
            }
        }
        r += static_cast<Index>(batch.size());
    }
    return rank;
}

struct Network {
    Matrix a;
    Indices sources, probes, load_slots;

    Network(const PexResult& p, const SpiceTransient& t) {
        require(p.ok && p.mutual_inductances.empty(), "Need valid PEX without mutual inductors");
        require(t.step_s > 0 && std::isfinite(t.step_s) && !t.drives.empty() && !t.probes.empty(),
                "Need a positive time step, drive and probe");
        a.dt = t.step_s;
        Graph graph;
        std::map<std::string, Index> nodes;
        auto node = [&](const std::string& name) {
            require(!name.empty() && graph.size() < std::numeric_limits<Index>::max(), "Invalid PEX node");
            auto [it, added] = nodes.try_emplace(name, static_cast<Index>(graph.size()));
            if (added) graph.emplace_back();
            return it->second;
        };
        auto stamp = [&](const auto& part, double value, double Entry::*field) {
            require(value > 0 && std::isfinite(value) && part.node_a != part.node_b, "Invalid PEX passive");
            auto add = [&](const std::string& from, const std::string& to) {
                if (from == "0") return;
                const Index i = node(from), j = to == "0" ? i : node(to);
                graph[i][i].*field += value;
                if (j != i) graph[i][j].*field -= value;
            };
            add(part.node_a, part.node_b);
            add(part.node_b, part.node_a);
        };
        for (const auto& r : p.resistors) stamp(r, 1 / r.r_ohm, &Entry::g);
        for (const auto& c : p.capacitors) stamp(c, c.c_f, &Entry::c);
        for (const auto& l : p.inductors) stamp(l, 1 / l.l_h, &Entry::l);
        const auto rank = eliminate(graph);
        auto lookup = [&](const std::string& name) {
            require(nodes.contains(name), "Unknown or ground PEX node");
            return rank[nodes.at(name)];
        };
        const auto steps = t.drives.front().amperes.size();
        for (const auto& d : t.drives) {
            require(steps && d.amperes.size() == steps &&
                        std::all_of(d.amperes.begin(), d.amperes.end(), [](double x) { return std::isfinite(x); }),
                    "Invalid drive waveform");
            sources.push_back(lookup(d.node));
        }
        for (const auto& name : t.probes) probes.push_back(lookup(name));
        std::map<Index, Index> slots;
        for (const auto& load : t.loads) {
            require(bool(load.evaluate), "Missing shunt evaluator");
            const Index i = lookup(load.node);
            const auto [it, added] = slots.try_emplace(i, static_cast<Index>(slots.size()));
            if (added) a.loads.push_back(i);
            load_slots.push_back(it->second);
        }

        Indices inverse(rank.size()), level(rank.size());
        for (Index i = 0; i < rank.size(); ++i) inverse[rank[i]] = i;
        std::vector<Indices> groups;
        a.row.push_back(0);
        for (Index i = 0; i < rank.size(); ++i) {
            std::map<Index, Entry> sorted;
            for (auto [j, value] : graph[inverse[i]]) sorted.emplace(rank[j], value);
            for (auto [j, value] : sorted) {
                if (j < i) level[i] = std::max(level[i], level[j] + 1);
                require(a.col.size() < std::numeric_limits<Index>::max(), "PEX fill exceeds 32-bit indices");
                if (j == i) a.diag.push_back(static_cast<Index>(a.col.size()));
                a.col.push_back(j);
                a.g.push_back(value.g);
                a.c.push_back(value.c);
                a.l.push_back(value.l);
            }
            a.row.push_back(static_cast<Index>(a.col.size()));
            if (level[i] == groups.size()) groups.emplace_back();
            groups[level[i]].push_back(i);
        }
        a.levels.push_back(0);
        for (const auto& group : groups) {
            a.order.insert(a.order.end(), group.begin(), group.end());
            a.levels.push_back(static_cast<Index>(a.order.size()));
        }
        for (Index i = 0; i < a.size(); ++i)
            for (Index k = a.row[i]; k < a.row[i + 1]; ++k) {
                const Index j = a.col[k];
                auto it = std::lower_bound(a.col.begin() + a.row[j], a.col.begin() + a.row[j + 1], i);
                a.mirror.push_back(static_cast<Index>(it - a.col.begin()));
            }
    }
};

// For positive passive networks symmetric LU is LDL^T. No pivot permutations
// are needed. Reject a bad pivot instead of adding a fictitious ground path.
Vec direct(const Matrix& a, Vec f, Vec x) {
    for (Index i = 0; i < a.size(); ++i) {
        for (Index k = a.row[i]; k <= a.diag[i]; ++k) {
            const Index j = a.col[k];
            Index b = a.row[j];
            for (Index h = a.row[i]; h < k; ++h) {
                while (a.col[b] < a.col[h]) ++b;
                if (a.col[b] == a.col[h]) f[k] -= f[h] * f[a.diag[a.col[h]]] * f[b];
            }
            if (i != j) {
                f[k] /= f[a.diag[j]];
                x[i] -= f[k] * x[j];
            }
        }
        check(f[a.diag[i]] > 0 && std::isfinite(f[a.diag[i]]), "Singular or nonfinite PEX pivot");
    }
    for (Index i = a.size(); i-- > 0;) {
        x[i] /= f[a.diag[i]];
        for (Index k = a.diag[i] + 1; k < a.row[i + 1]; ++k) x[i] -= f[a.mirror[k]] * x[a.col[k]];
    }
    return x;
}

struct Host final : Solver {
    const Matrix& a;
    Vec base, prev, old, history, guess;
    [[maybe_unused]] bool cuda;
    Host(const Matrix& matrix, bool use_cuda)
        : a(matrix), base(a.g), prev(a.size()), old(prev), history(prev), guess(prev), cuda(use_cuda) {
        for (Index k = 0; k < base.size(); ++k) base[k] += a.c[k] / a.dt + a.l[k] * a.dt;
    }
    Iteration solve(const Vec& drive, const Vec& slope, const Vec& offset, bool first, bool,
                    SpiceWaveforms& stats) override {
        Vec rhs = drive, values = base;
        if (first) guess = prev;
        for (Index i = 0; i < a.size(); ++i) {
            rhs[i] -= history[i];
            for (Index k = a.row[i]; k < a.row[i + 1]; ++k) rhs[i] += a.c[k] / a.dt * prev[a.col[k]];
        }
        for (Index k = 0; k < a.loads.size(); ++k) {
            values[a.diag[a.loads[k]]] += slope[k];
            rhs[a.loads[k]] += offset[k];
        }
        Iteration result;
#ifdef KR_SPICE_CUDSS
        if (cuda)
            result.x = cudss(a, values, rhs);
        else
#endif
            result.x = direct(a, values, rhs);
        ++stats.direct_solves;
        result.converged = true;
        for (Index i = 0; i < a.size(); ++i) {
            const auto& x = result.x;
            double residual = -rhs[i], scale = std::abs(rhs[i]), charge = 0;
            for (Index k = a.row[i]; k < a.row[i + 1]; ++k) {
                const Index j = a.col[k];
                residual += values[k] * x[j];
                scale += std::abs(values[k] * x[j]);
                charge += a.c[k] * (x[j] - 2 * prev[j] + old[j]);
            }
            check(std::isfinite(x[i]) && std::isfinite(scale) && std::isfinite(charge) &&
                      std::abs(residual) <= 1e-12 + 1e-12 * scale,
                  "Nonfinite or inaccurate PEX solution");
            result.charge_error = std::max(result.charge_error, 0.5 * std::abs(charge));
            if (std::abs(x[i] - guess[i]) > 1e-9 + 1e-6 * std::max(std::abs(x[i]), std::abs(guess[i])))
                result.converged = false;
        }
        guess = result.x;
        return result;
    }
    void accept() override {
        old.swap(prev);
        prev.swap(guess);
        for (Index i = 0; i < a.size(); ++i)
            for (Index k = a.row[i]; k < a.row[i + 1]; ++k) history[i] += a.dt * a.l[k] * prev[a.col[k]];
    }
};

SpiceWaveforms run(const Network& net, const SpiceTransient& t, Solver& solver, SpiceBackend backend) {
    SpiceWaveforms stats;
    stats.used = backend;
    stats.volts.resize(net.probes.size());
    const Matrix& a = net.a;
    Vec x(a.size());
    for (std::size_t step = 0; step < t.drives.front().amperes.size(); ++step) {
        Vec drive(a.size());
        for (Index j = 0; j < net.sources.size(); ++j) drive[net.sources[j]] += t.drives[j].amperes[step];
        bool polish = false;
        for (unsigned iter = 0;; ++iter) {
            check(iter < 50, "PEX Newton iterations did not converge");
            Vec slope(a.loads.size()), offset(a.loads.size());
            for (std::size_t j = 0; j < t.loads.size(); ++j) {
                const Index k = net.load_slots[j];
                const double v = x[a.loads[k]];
                const auto [current, derivative] = t.loads[j].evaluate(v, (step + 1) * a.dt);
                check(std::isfinite(current) && std::isfinite(derivative) && derivative >= 0,
                      "Invalid nonlinear shunt stamp");
                slope[k] += derivative;
                offset[k] += derivative * v - current;
            }
            auto r = solver.solve(drive, slope, offset, iter == 0, t.chord && iter > 0 && !polish, stats);
            x.swap(r.x);
            polish = r.polish;
            if (polish) ++stats.polish_steps;
            if (a.loads.empty() || (r.converged && !polish)) {
                solver.accept();
                stats.max_charge_error_c = std::max(stats.max_charge_error_c, r.charge_error);
                break;
            }
        }
        for (Index i = 0; i < net.probes.size(); ++i) stats.volts[i].push_back(x[net.probes[i]]);
    }
    return stats;
}
}  // namespace
}  // namespace kr::spice

namespace kr {
SpiceWaveforms simulate_pex_transient(const PexResult& p, const SpiceTransient& t) {
    using namespace spice;
    const Network net(p, t);
    Host cpu(net.a, false);
    auto reference = run(net, t, cpu, SpiceBackend::Cpu);
    if (t.backend == SpiceBackend::Cpu) return reference;
    try {
        if (net.a.size() < std::max(5000u, t.min_nodes))
            throw Failure(SpiceRefusal::Small, "Below SPICE GPU node threshold");
        if (t.device_limits) {
            if (t.device_limits->float64 != gpu::Flag::Yes)
                throw Failure(SpiceRefusal::NoFloat64, "Device probe does not permit FP64");
            if (workspace_bytes(net.a) > t.device_limits->max_buffer_bytes)
                throw Failure(SpiceRefusal::Memory, "Device probe reports insufficient storage");
        }
        std::unique_ptr<Solver> solver;
#ifdef KR_SPICE_VULKAN
        if (t.backend == SpiceBackend::Vulkan) solver = vulkan(net.a, t.pcg_iterations, t.vulkan_device);
#endif
#ifdef KR_SPICE_CUDSS
        if (t.backend == SpiceBackend::Cudss) solver = std::make_unique<Host>(net.a, true);
#endif
        if (!solver)
            throw Failure(SpiceRefusal::NotBuilt, t.backend == SpiceBackend::Cudss
                                                      ? "CUDA cuDSS unavailable in this build"
                                                      : "Vulkan SPICE unavailable in this build");
        auto result = run(net, t, *solver, t.backend);
        for (std::size_t i = 0; i < result.volts.size(); ++i) {
            double sum = 0;
            for (std::size_t j = 0; j < result.volts[i].size(); ++j) {
                const double error = std::abs(result.volts[i][j] - reference.volts[i][j]);
                sum += error * error;
                result.peak_v = std::max(result.peak_v, error);
            }
            result.rms_v = std::max(result.rms_v, std::sqrt(sum / result.volts[i].size()));
        }
        if (!(result.rms_v <= 0.001 && result.peak_v <= 0.005))
            throw Failure(SpiceRefusal::Accuracy, "PEX waveform exceeds 1 mV RMS or 5 mV peak");
        return result;
    } catch (const Failure& e) {
        reference.refusal = e.reason;
        reference.diagnostic = e.what();
        return reference;
    }
}
}  // namespace kr
