// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_transient_nl.hpp"
#include "kr/field_dataset_pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <set>
#include <stdexcept>

namespace kr::thermal_nl {
namespace {
using C = std::complex<double>;
template <class T> using Matrix = std::vector<std::vector<T>>;
using Table = Matrix<double>;
constexpr double sigma = 5.670374419e-8;
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}
bool nonnegative(double x) {
    return x >= 0 && std::isfinite(x);
}
bool weights(const Values& v, size_t n) {
    return v.size() == n && std::all_of(v.begin(), v.end(), nonnegative) &&
           std::abs(std::accumulate(v.begin(), v.end(), 0.) - 1) < 1e-10;
}
template <class T> bool solve(Matrix<T> a, std::vector<T>& b) {
    const auto n = b.size();
    for (size_t i = 0; i < n; ++i) {
        auto p = i;
        for (size_t j = i + 1; j < n; ++j)
            if (std::abs(a[j][i]) > std::abs(a[p][i])) p = j;
        if (!positive(std::abs(a[p][i]))) return false;
        std::swap(a[i], a[p]);
        std::swap(b[i], b[p]);
        for (size_t j = i + 1; j < n; ++j)
            if (a[j][i] != T{}) {
                const T f = a[j][i] / a[i][i];
                b[j] -= f * b[i];
                for (size_t k = i + 1; k < n; ++k)
                    a[j][k] -= f * a[i][k];
            }
    }
    for (auto i = n; i-- > 0;) {
        for (auto j = i + 1; j < n; ++j)
            b[i] -= a[i][j] * b[j];
        b[i] /= a[i][i];
        if (!std::isfinite(std::abs(b[i]))) return false;
    }
    return true;
}

struct Cell {
    double fraction[4]{}; // volume-weighted basis means
    double g[4][4]{};     // integral grad Ni . grad Nj
};
struct Model {
    const Mesh& mesh;
    Values mass;
    std::vector<Cell> cells;
    unsigned count;
    explicit Model(const Mesh& m) : mesh(m), count(m.geometry == Geometry::Solid ? 4 : 3) {}
    bool prepare(const Values& t, const Values& w, field::Dataset* output = nullptr) {
        const size_t n = mesh.nodes.size();
        if (!n || n > 512 || t.size() != n || w.size() != n || mesh.elements.empty() ||
            (mesh.geometry == Geometry::Plane && !positive(mesh.thickness_m)))
            return false;
        mass.assign(n, 0);
        for (size_t i = 0; i < n; ++i) {
            auto& node = mesh.nodes[i];
            if (!positive(t[i]) || !std::isfinite(w[i]) || (node.fixed_k && !positive(*node.fixed_k)) ||
                (mesh.geometry == Geometry::Axisymmetric && node.xyz_m[0] < 0))
                return false;
        }
        for (auto& f : mesh.films)
            if (f.node >= n || !positive(f.area_m2) || !positive(f.ambient_k) || !nonnegative(f.emissivity) ||
                f.emissivity > 1 || !f.h_w_m2k || !nonnegative(*f.h_w_m2k))
                return false;
        for (auto& e : mesh.elements) {
            if (!positive(e.k_w_mk) || !std::isfinite(e.reference_k) || !std::isfinite(e.slope_w_mk2) ||
                !e.capacity_j_m3k || !positive(*e.capacity_j_m3k))
                return false;
            // Invert the affine map by reciprocal basis vectors. Embed a
            // triangle in a unit prism for the same cross-product formula.
            double a[3][3] = {{}, {}, {0, 0, 1}}, grad[4][3]{};
            double r = 0;
            for (unsigned i = 0; i < count; ++i) {
                if (e.nodes[i] >= n) return false;
                auto& x = mesh.nodes[e.nodes[i]].xyz_m;
                r += x[0] / count;
                if (i)
                    for (unsigned d = 0; d < count - 1; ++d)
                        a[i - 1][d] = x[d] - mesh.nodes[e.nodes[0]].xyz_m[d];
            }
            for (int i = 0; i < 3; ++i)
                for (int d = 0; d < 3; ++d) {
                    auto& b = a[(i + 1) % 3];
                    auto& c = a[(i + 2) % 3];
                    grad[i + 1][d] = b[(d + 1) % 3] * c[(d + 2) % 3] - b[(d + 2) % 3] * c[(d + 1) % 3];
                }
            const double det = std::inner_product(a[0], a[0] + 3, grad[1], 0.);
            const double volume =
                std::abs(det) * (count == 4 ? 1. / 6
                                            : (mesh.geometry == Geometry::Plane ? mesh.thickness_m / 2
                                                                                : std::numbers::pi * r));
            if (!positive(volume)) return false;
            for (unsigned i = 1; i < count; ++i)
                for (int d = 0; d < 3; ++d)
                    grad[0][d] -= grad[i][d];
            auto& cell = cells.emplace_back();
            for (unsigned i = 0; i < count; ++i) {
                // In a revolved triangle the volume measure contains r.
                // Integral r Ni / integral r = (sum rj + ri)/(4 sum rj).
                cell.fraction[i] = mesh.geometry == Geometry::Axisymmetric
                                       ? (1 + mesh.nodes[e.nodes[i]].xyz_m[0] / (3 * r)) / 4
                                       : 1. / count;
                mass[e.nodes[i]] += volume * (*e.capacity_j_m3k) * cell.fraction[i];
                for (unsigned j = 0; j < count; ++j)
                    cell.g[i][j] =
                        volume / (det * det) * std::inner_product(grad[i], grad[i] + 3, grad[j], 0.);
            }
            if (output) {
                // Compute the discontinuous cell flux before discarding the inverse map.
                const double k = conductivity(cells.size() - 1, t);
                if (!positive(k)) return false;
                field::Sample s;
                s.weight = mesh.geometry == Geometry::Axisymmetric ? std::abs(det) / 2 : volume;
                for (unsigned i = 0; i < count; ++i) {
                    const auto node = e.nodes[i];
                    s.scalar += t[node] / count;
                    for (unsigned d = 0; d < count - 1; ++d) {
                        const auto axis = mesh.geometry == Geometry::Axisymmetric && d == 1 ? 2 : d;
                        s.position[axis] += mesh.nodes[node].xyz_m[d] / count;
                        s.q[axis] -= k * (t[node] - t[e.nodes[0]]) * grad[i][d] / det;
                    }
                }
                output->samples.push_back(s);
            }
        }
        return std::all_of(mass.begin(), mass.end(), positive);
    }
    // Every steady connected component needs a path to a temperature
    // reference, even if the initial vector happens to have zero residual.
    bool anchored() const {
        std::vector<unsigned> label(mass.size());
        std::iota(label.begin(), label.end(), 0u);
        auto root = [&](unsigned i) {
            while (label[i] != i)
                i = label[i];
            return i;
        };
        for (auto& e : mesh.elements)
            for (unsigned j = 1; j < count; ++j)
                label[root(e.nodes[j])] = root(e.nodes[0]);
        std::set<unsigned> fixed;
        for (unsigned i = 0; i < mass.size(); ++i)
            if (mesh.nodes[i].fixed_k) fixed.insert(root(i));
        for (auto& f : mesh.films)
            if (*f.h_w_m2k > 0 || f.emissivity > 0) fixed.insert(root(f.node));
        for (unsigned i = 0; i < mass.size(); ++i)
            if (!fixed.count(root(i))) return false;
        return true;
    }
    double conductivity(size_t l, const Values& t) const {
        auto& e = mesh.elements[l];
        double mean = 0;
        for (unsigned j = 0; j < count; ++j) {
            double x = t[e.nodes[j]];
            if (!positive(e.k_w_mk + e.slope_w_mk2 * (x - e.reference_k))) return 0;
            mean += x * cells[l].fraction[j];
        }
        return e.k_w_mk + e.slope_w_mk2 * (mean - e.reference_k);
    }
    static double outward(const Film& f, double x) {
        double y = f.ambient_k;
        return f.area_m2 * (x - y) * (*f.h_w_m2k + f.emissivity * sigma * (x + y) * (x * x + y * y));
    }
    bool flux(const Values& t, Values& q, Table& jac) const {
        q.assign(t.size(), 0);
        jac.assign(t.size(), Values(t.size()));
        for (size_t l = 0; l < cells.size(); ++l) {
            auto& e = mesh.elements[l];
            const double k = conductivity(l, t);
            if (!positive(k)) return false;
            for (unsigned i = 0; i < count; ++i) {
                auto row = e.nodes[i];
                double f = 0;
                for (unsigned j = 0; j < count; ++j)
                    f += cells[l].g[i][j] * (t[e.nodes[j]] - t[row]);
                q[row] += k * f;
                for (unsigned j = 0; j < count; ++j)
                    jac[row][e.nodes[j]] += k * cells[l].g[i][j] + e.slope_w_mk2 * f * cells[l].fraction[j];
            }
        }
        for (auto& f : mesh.films) {
            unsigned i = f.node;
            double x = t[i], rad = f.emissivity * sigma;
            q[i] += outward(f, x);
            jac[i][i] += f.area_m2 * (*f.h_w_m2k + 4 * rad * x * x * x);
        }
        return true;
    }
    void clamp(Values& t) const {
        for (size_t i = 0; i < t.size(); ++i)
            if (mesh.nodes[i].fixed_k) t[i] = *mesh.nodes[i].fixed_k;
    }
    Solution advance(Values t, const Values& w, const Pulse* p = nullptr,
                     const Values* older = nullptr) const {
        clamp(t);
        const auto n = t.size();
        const bool cn = p && p->method == Step::CrankNicolson;
        const double theta = cn ? .5 : 1;
        Values old = t, prior(n), res;
        Table jac;
        if (cn && !flux(old, prior, jac)) return {};
        Solution failure{State::Unresolved, {}, 1};
        if (!p && !anchored()) return failure;
        double scale = 0, imbalance = 0;
        auto evaluate = [&](const Values& x) {
            if (!std::all_of(x.begin(), x.end(), positive) || !flux(x, res, jac))
                return std::numeric_limits<double>::infinity();
            double norm = 0;
            // Check the external power ledger independently of the free-row
            // residual norm. Internal conduction cancels by partition of unity.
            double incoming = 0, outgoing = 0;
            auto account = [&](double watts) {
                if (watts >= 0)
                    incoming += watts;
                else
                    outgoing -= watts;
            };
            for (auto& f : mesh.films)
                account(-theta * outward(f, x[f.node]) - (1 - theta) * outward(f, old[f.node]));
            for (size_t i = 0; i < n; ++i) {
                const double c = p ? mass[i] / p->dt_s : 0;
                const double storage =
                    c * ((x[i] - old[i]) + (older && !cn ? .5 * (x[i] - 2 * old[i] + (*older)[i]) : 0));
                double loss = theta * res[i] + (1 - theta) * prior[i];
                res[i] = storage + loss - w[i];
                account(w[i]);
                account(-storage);
                if (mesh.nodes[i].fixed_k) {
                    account(res[i]);
                    std::fill(jac[i].begin(), jac[i].end(), 0);
                    jac[i][i] = 1;
                    res[i] = 0; // the unconstrained residual is the thermostat reaction
                } else {
                    for (double& v : jac[i])
                        v *= theta;
                    jac[i][i] += c * (older && !cn ? 1.5 : 1);
                    norm += std::abs(res[i]);
                }
            }
            scale = std::max(incoming, outgoing);
            imbalance = scale > 0 ? std::abs(incoming - outgoing) / scale : 0;
            return norm;
        };
        double norm = evaluate(t);
        for (unsigned it = 0; it <= mesh.newton_limit && std::isfinite(norm) && std::isfinite(scale); ++it) {
            if (norm <= 1e-10 * std::max(scale, 1.) && imbalance < .01)
                return {State::Balanced, t, imbalance};
            if (it == mesh.newton_limit || !solve(std::move(jac), res)) break;
            Values delta = res, trial(n);
            bool accepted = false;
            for (double alpha = 1; alpha >= 1. / 4096; alpha *= .5) {
                for (size_t i = 0; i < n; ++i)
                    trial[i] = t[i] - alpha * delta[i];
                double next = evaluate(trial);
                if (next < norm) {
                    t = trial;
                    norm = next;
                    accepted = true;
                    break;
                }
            }
            if (!accepted) break;
        }
        return failure;
    }
};
} // namespace

Solution steady(const Mesh& m, const Values& t, const Values& w) {
    Model model(m);
    return model.prepare(t, w) ? model.advance(t, w) : Solution{};
}
History pulse(const Mesh& m, const Values& t, const Values& source, const Values& sensor, const Pulse& p) {
    Model model(m);
    History h;
    if (!model.prepare(t, source) || !weights(source, t.size()) || !weights(sensor, t.size()) ||
        !positive(p.dt_s) || !positive(p.peak_w) || !p.steps || !p.on_steps || p.on_steps > p.period_steps ||
        p.steps > 1000000 / t.size())
        return h;
    Values x = t, older, w(t.size());
    model.clamp(x);
    const double initial = std::inner_product(sensor.begin(), sensor.end(), x.begin(), 0.);
    for (unsigned i = 0; i < p.steps; ++i) {
        bool on = i % p.period_steps < p.on_steps;
        for (size_t j = 0; j < t.size(); ++j)
            w[j] = on ? p.peak_w * source[j] : 0;
        auto s = model.advance(x, w, &p, i ? &older : nullptr);
        h.state = s.state;
        if (h.state != State::Balanced) break;
        older = x;
        x = s.kelvin;
        h.z_k_w.push_back((std::inner_product(sensor.begin(), sensor.end(), x.begin(), 0.) - initial) /
                          p.peak_w);
        h.samples.push_back(std::move(s));
    }
    return h;
}
Transfer transfer(const Mesh& m, const Values& t, const Values& w, const std::vector<Footprint>& ports,
                  double hz, double peak, double swing) {
    Model model(m);
    Transfer result;
    if (!model.prepare(t, w) || ports.empty() || ports.size() > 128 || !nonnegative(hz) || !positive(peak) ||
        !positive(swing))
        return {};
    std::set<std::string> names;
    for (auto& f : ports) {
        if (f.name.empty() || !names.insert(f.name).second || !weights(f.weights, t.size())) return {};
        result.ports.push_back(f.name);
    }
    auto bias = model.advance(t, w);
    Transfer failure;
    failure.state = State::Unresolved;
    if (bias.state != State::Balanced) return failure;
    Values q;
    Table j;
    model.flux(bias.kelvin, q, j);
    const auto n = t.size();
    Matrix<C> a(n, std::vector<C>(n));
    for (size_t i = 0; i < n; ++i) {
        if (m.nodes[i].fixed_k) {
            a[i][i] = 1;
            continue;
        }
        std::copy(j[i].begin(), j[i].end(), a[i].begin());
        a[i][i] += C(0, 2 * std::numbers::pi * hz * model.mass[i]);
    }
    result.k_w.assign(ports.size(), std::vector<C>(ports.size()));
    for (size_t l = 0; l < ports.size(); ++l) {
        std::vector<C> x(n);
        for (size_t i = 0; i < n; ++i)
            if (!m.nodes[i].fixed_k) x[i] = ports[l].weights[i];
        if (!solve(a, x)) return failure;
        C residual{};
        for (size_t i = 0; i < n; ++i) {
            double dt = peak * std::abs(x[i]);
            if (dt > swing || dt >= bias.kelvin[i]) return {};
            if (!m.nodes[i].fixed_k)
                residual +=
                    std::inner_product(a[i].begin(), a[i].end(), x.begin(), C{}) - ports[l].weights[i];
        }
        result.worst_imbalance = std::max(result.worst_imbalance, std::abs(residual));
        if (!(result.worst_imbalance < .01)) return failure;
        for (auto& e : m.elements)
            for (unsigned i = 0; i < model.count; ++i) {
                double k = e.k_w_mk + e.slope_w_mk2 * (bias.kelvin[e.nodes[i]] - e.reference_k);
                if (std::abs(e.slope_w_mk2) * peak * std::abs(x[e.nodes[i]]) > .05 * k) return {};
            }
        for (auto& f : m.films)
            if (f.emissivity > 0 && std::pow(1 + peak * std::abs(x[f.node]) / bias.kelvin[f.node], 3) > 1.05)
                return {};
        for (size_t k = 0; k < ports.size(); ++k)
            result.k_w[k][l] = std::inner_product(x.begin(), x.end(), ports[k].weights.begin(), C{});
    }
    result.state = State::Balanced;
    return result;
}

Extraction extract(const Package& p, const Values& watts) {
    if (!p.nx || !p.ny || p.nx > 128 || p.ny > 128 / p.nx || !p.dies || p.dies > p.nx * p.ny ||
        watts.size() != p.dies || p.die.size() != p.nx * p.ny ||
        !std::all_of(watts.begin(), watts.end(), nonnegative) || !positive(p.pitch_m) ||
        !positive(p.bump_area_m2) || !positive(p.gap_m) || !positive(p.interposer_m) || !positive(p.bump_k) ||
        !positive(p.underfill_k) || !positive(p.interposer_k) || !p.backside_h || !positive(*p.backside_h))
        return {};
    const double area = p.pitch_m * p.pitch_m;
    if (area <= p.bump_area_m2) return {};
    const unsigned n = p.nx * p.ny, d = p.dies;
    Table a(n + d, Values(n + d));
    auto connect = [](Table& g, unsigned i, unsigned j, double k) {
        g[i][i] += k;
        g[j][j] += k;
        g[i][j] -= k;
        g[j][i] -= k;
    };
    double bump = p.bump_k * p.bump_area_m2 / p.gap_m;
    for (unsigned i = 0; i < n; ++i) {
        if (p.die[i] >= d) return {};
        unsigned j = i + d;
        connect(a, p.die[i], j, bump + p.underfill_k * (area - p.bump_area_m2) / p.gap_m);
        if (i % p.nx) connect(a, j, j - 1, p.interposer_k * p.interposer_m);
        if (i >= p.nx) connect(a, j, j - p.nx, p.interposer_k * p.interposer_m);
        a[j][j] += area / (p.interposer_m / p.interposer_k + 1 / *p.backside_h);
    }
    Extraction r;
    auto response = [&](const Table& g, Values& x) {
        x.resize(d + n);
        double input = std::accumulate(x.begin(), x.end(), 0.);
        if (!solve(g, x)) return false;
        double output = 0;
        for (unsigned j = d; j < d + n; ++j)
            output += x[j] * area / (p.interposer_m / p.interposer_k + 1 / *p.backside_h);
        x.resize(d);
        return input == 0 ? output == 0 : std::abs(output - input) < .01 * input;
    };
    r.resistance_k_w.assign(d, Values(d));
    for (unsigned j = 0; j < d; ++j) {
        Values x(d);
        x[j] = 1;
        if (!response(a, x)) return {};
        for (unsigned i = 0; i < d; ++i)
            r.resistance_k_w[i][j] = x[i];
    }
    r.hotspot_k = watts;
    if (!response(a, r.hotspot_k)) return {};
    for (unsigned i = 0; i < n; ++i) {
        auto g = a;
        connect(g, p.die[i], d + i, -bump);
        Values x = watts;
        if (!response(g, x)) return {};
        for (unsigned j = 0; j < d; ++j)
            x[j] -= r.hotspot_k[j];
        r.open_delta_k.push_back(x);
    }
    r.state = State::Balanced;
    return r;
}
} // namespace kr::thermal_nl

namespace kr::field {
Dataset from_thermal(const thermal_nl::Mesh& mesh, const thermal_nl::Solution& solution, Domains ids) {
    using namespace thermal_nl;
    Dataset out;
    out.has_j = false;
    if (solution.state != State::Balanced || ids.size() != mesh.elements.size() ||
        !Model(mesh).prepare(solution.kelvin, Values(mesh.nodes.size()), &out))
        throw std::invalid_argument("field.thermal");
    for (std::size_t i = 0; i < ids.size(); ++i) out.samples[i].domain = ids[i];
    for (auto& node : mesh.nodes) {
        auto x = node.xyz_m;
        if (mesh.geometry == Geometry::Axisymmetric) x = {x[0], 0, x[1]};
        if (mesh.geometry == Geometry::Plane) x[2] = 0;
        out.include(x);
    }
    if (mesh.geometry == Geometry::Plane) {
        out.extent->low[2] = -mesh.thickness_m / 2;
        out.extent->high[2] = mesh.thickness_m / 2;
    }
    out.validate();
    return out;
}
} // namespace kr::field
