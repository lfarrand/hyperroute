// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/package_micromech_fem.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace kr::fem {
using std::numbers::pi;
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
namespace detail {
void require(bool ok, const char* msg) {
    if (!ok)
        throw std::invalid_argument(msg);
}
System::System(size_t count, size_t band) : n(count), width(band + 1) {
    require(width && n && width <= n && n <= 100000000 / width, "invalid or excessive matrix band");
    data.resize(n * width);
}
double& System::at(size_t i, size_t j) {
    if (i > j)
        std::swap(i, j);
    require(j < n && j - i < width, "outside matrix band");
    return data[i * width + j - i];
}
// Scale before elimination so the pivot check is independent of stiffness units.
std::vector<double> System::solve(std::vector<double> b,
                                  const std::vector<std::optional<double>>& fixed) const {
    require(b.size() == n && fixed.size() == n, "invalid right hand side");
    System a = *this;
    std::vector<double> scale(n, 1);
    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < std::min(n, i + width); j++) {
            if (fixed[i])
                b[j] -= a.at(i, j) * *fixed[i];
            if (fixed[j])
                b[i] -= a.at(i, j) * *fixed[j];
            if (fixed[i] || fixed[j])
                a.at(i, j) = 0;
        }
        if (fixed[i]) {
            b[i] = *fixed[i];
            a.at(i, i) = 1;
        }
        require(a.at(i, i) > 0, "unsupported degree of freedom");
        scale[i] = 1 / std::sqrt(a.at(i, i));
        b[i] *= scale[i];
    }
    for (size_t i = 0; i < n; i++)
        for (size_t j = i; j < std::min(n, i + width); j++)
            a.at(i, j) *= scale[i] * scale[j];
    for (size_t i = 0; i < n; i++) {
        auto row = a.data.data() + i * width;
        require(row[0] > 1e-13, "singular stiffness");
        double inv = 1 / row[0];
        size_t end = std::min(n - i, width);
        for (size_t j = 1; j < end; j++) {
            if (row[j] == 0)
                continue;
            double factor = row[j] * inv;
            auto dest = row + j * width;
            for (size_t k = j; k < end; k++)
                dest[k - j] -= factor * row[k];
            b[i + j] -= factor * b[i];
        }
    }
    for (size_t i = n; i-- > 0;) {
        for (size_t j = i + 1; j < std::min(n, i + width); j++)
            b[i] -= a.at(i, j) * b[j];
        b[i] /= a.at(i, i);
        require(std::isfinite(b[i]), "nonfinite solution");
    }
    for (size_t i = 0; i < n; i++)
        b[i] *= scale[i];
    return b;
}
constexpr int edge[][2] = {{0, 1}, {1, 2}, {2, 0}, {0, 3}, {1, 3}, {2, 3}};
Vec cross(Vec a, Vec b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
Shape shape(const Mesh& mesh, const Element& e, std::array<double, 4> l, double weight) {
    Shape q;
    int d = mesh.dim(), corners = d + 1;
    require(e.nodes.size() == size_t(corners) || e.nodes.size() == size_t(d == 2 ? 6 : 10),
            "invalid simplex order");
    q.count = int(e.nodes.size());
    Vec dl[] = {{-1, -1, d == 3 ? -1. : 0.}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Vec jac[3]{};
    if (d == 2)
        jac[2][2] = 1;
    for (int i = 0; i < q.count; i++) {
        require(e.nodes[i] < mesh.points.size(), "unknown node");
        Vec g{};
        if (i < corners) {
            bool quadratic = q.count > corners;
            q.n[i] = quadratic ? l[i] * (2 * l[i] - 1) : l[i];
            for (int j = 0; j < d; j++)
                g[j] = dl[i][j] * (quadratic ? 4 * l[i] - 1 : 1);
        } else {
            auto [a, b] = edge[i - corners];
            q.n[i] = 4 * l[a] * l[b];
            for (int j = 0; j < d; j++)
                g[j] = 4 * (l[a] * dl[b][j] + l[b] * dl[a][j]);
        }
        q.grad[i] = g;
        auto x = mesh.points[e.nodes[i]];
        for (int j = 0; j < d; j++) {
            q.x[j] += q.n[i] * x[j];
            for (int k = 0; k < d; k++)
                jac[k][j] += x[j] * g[k];
        }
    }
    Vec cof[] = {cross(jac[1], jac[2]), cross(jac[2], jac[0]), cross(jac[0], jac[1])};
    double det = std::inner_product(jac[0].begin(), jac[0].end(), cof[0].begin(), 0.);
    require(std::isfinite(det) && std::abs(det) > 0, "degenerate simplex");
    for (int i = 0; i < q.count; i++) {
        Vec g = q.grad[i];
        for (int j = 0; j < d; j++) {
            q.grad[i][j] = 0;
            for (int k = 0; k < d; k++)
                q.grad[i][j] += g[k] * cof[k][j] / det;
        }
    }
    q.dv = weight * std::abs(det) *
           (d == 3                            ? 1
            : mesh.mode == Mode::axisymmetric ? 2 * pi * q.x[0]
                                              : mesh.depth_mm);
    require(q.dv > 0 && std::isfinite(q.dv), "invalid volume");
    return q;
}
std::vector<Shape> quadrature(const Mesh& mesh, const Element& e) {
    int d = mesh.dim();
    double b = d == 2 ? 1. / 6 : (5 - std::sqrt(5.)) / 20;
    std::vector<Shape> result;
    for (int i = 0; i <= d; i++) {
        std::array<double, 4> l{b, b, b, d == 2 ? 0 : b};
        l[i] = 1 - d * b;
        result.push_back(shape(mesh, e, l, d == 2 ? 1. / 6 : 1. / 24));
    }
    return result;
}
} // namespace detail
using detail::require;
namespace {
template <size_t N> auto inverse(const std::array<std::array<double, N>, N>& a) {
    detail::System sys(N, N - 1);
    auto result = a;
    for (size_t i = 0; i < N; i++)
        for (size_t j = i; j < N; j++) {
            require(std::isfinite(a[i][j]) && a[i][j] == a[j][i], "invalid stiffness symmetry");
            sys.at(i, j) = a[i][j];
        }
    for (size_t i = 0; i < N; i++) {
        std::vector<double> v(N);
        v[i] = 1;
        auto col = sys.solve(v, std::vector<std::optional<double>>(N));
        for (size_t j = i; j < N; j++)
            result[i][j] = result[j][i] = col[j];
    }
    return result;
}
} // namespace
Matrix orthotropic(Vec e, Vec nu, Vec g) {
    Matrix s{};
    for (int i = 0; i < 3; i++) {
        int a = i == 2 ? 0 : i, b = i == 0 ? 1 : 2;
        s[i][i] = 1 / e[i];
        s[3 + i][3 + i] = 1 / g[i];
        s[a][b] = s[b][a] = -nu[i] / e[a];
    }
    return inverse(s);
}
Matrix isotropic(double e, double nu) {
    double g = e / (2 * (1 + nu));
    return orthotropic({e, e, e}, {nu, nu, nu}, {g, g, g});
}
namespace {
using detail::Shape;
double dot(const Tensor& a, const Tensor& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.);
}
Tensor mul(const Matrix& c, Tensor e) {
    Tensor s{};
    for (int i = 0; i < 6; i++)
        s[i] = dot(c[i], e);
    return s;
}
void add(Tensor& a, const Tensor& b, double scale) {
    for (int i = 0; i < 6; i++)
        a[i] += scale * b[i];
}
struct Memory {
    Tensor birth{}, previous{};
    std::vector<Tensor> overstress;
};
// Instantaneous strain step followed by a hold. For stress-controlled
// creep, subdivide the hold into stages to resolve redistribution.
struct Law {
    Matrix c{}, dev{};
    Tensor bias{}, free{};
    std::vector<double> decay;
    bool plane;
    std::array<Vec, 3> compliance{};
    static constexpr int out[] = {2, 4, 5};
    Law(const Model& model, const Element& e, const Shape& q, size_t step, size_t offset,
        const Memory& mem) {
        const auto& stage = model.stages[step];
        const auto& mat = model.materials[e.material];
        plane = model.mesh.mode == Mode::plane_stress;
        c = mat.stiffness;
        double t0 = *model.stages[e.birth].activation_c, t = 0, h = 0;
        for (int i = 0; i < q.count; i++) {
            t += q.n[i] * (stage.nodal_c.empty() ? stage.temperature_c : stage.nodal_c[e.nodes[i]]);
            if (!stage.swelling.empty())
                h += q.n[i] * stage.swelling[offset + i];
        }
        free = mem.birth;
        double hot = mat.tg_c ? std::max(0., t - *mat.tg_c) - std::max(0., t0 - *mat.tg_c) : 0;
        for (int i = 0; i < 3; i++)
            free[i] += mat.alpha[i] * (t - t0 - hot) + mat.above[i] * hot + h;
        double shift = 1;
        if (mat.shift) {
            auto w = *mat.shift;
            double dt = t - w.reference_c;
            require(w.c2 + dt > 0, "outside WLF range");
            shift = std::pow(10., -w.c1 * dt / (w.c2 + dt));
            require(shift > 0 && std::isfinite(shift), "invalid WLF factor");
        }
        if (!mat.prony.empty()) {
            require(stage.nodal_c.empty(), "hold requires uniform temperature");
            for (int i = 0; i < 6; i++)
                for (int j = 0; j < 6; j++)
                    dev[i][j] = c[3][3] * (i < 3 && j < 3 ? 2 * ((i == j) - 1. / 3) : double(i == j));
            auto prev = mul(dev, mem.previous);
            for (size_t k = 0; k < mat.prony.size(); k++) {
                auto [f, tau] = mat.prony[k];
                double a = std::exp(-stage.hold_s / (tau * shift));
                decay.push_back(a);
                for (int i = 0; i < 6; i++)
                    add(c[i], dev[i], f * (a - 1));
                add(bias, mem.overstress[k], a);
                add(bias, prev, -a * f);
            }
        }
        add(bias, mul(c, free), -1);
        if (plane) {
            std::array<Vec, 3> block{};
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++)
                    block[i][j] = c[out[i]][out[j]];
            compliance = inverse(block);
        }
    }
    Tensor reduce(Tensor s, Tensor* strain = nullptr) const {
        if (plane) {
            Tensor de{};
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++)
                    de[out[i]] -= compliance[i][j] * s[out[j]];
            add(s, mul(c, de), 1);
            if (strain)
                add(*strain, de, 1);
        }
        return s;
    }
    Tensor stress(Tensor& strain) const {
        Tensor s = mul(c, strain);
        add(s, bias, 1);
        return reduce(s, &strain);
    }
    void advance(Memory& m, Tensor strain, const Material& mat) const {
        add(strain, free, -1);
        auto delta = strain;
        add(delta, m.previous, -1);
        auto jump = mul(dev, delta);
        for (size_t i = 0; i < decay.size(); i++) {
            add(m.overstress[i], jump, mat.prony[i].fraction);
            for (auto& v : m.overstress[i])
                v *= decay[i];
        }
        m.previous = strain;
    }
};
Vec rotate(Vec u, double angle) {
    double c = std::cos(angle), s = std::sin(angle);
    return {c * u[0] - s * u[1], s * u[0] + c * u[1], u[2]};
}
double angle(const Model& m, size_t n) {
    return m.frame_rad.empty() ? 0 : m.frame_rad[n];
}
struct Basis {
    std::array<Tensor, 30> b{};
    Basis(const Model& m, const Element& e, const Shape& q) {
        int d = m.mesh.dim();
        for (int i = 0; i < q.count; i++)
            for (int j = 0; j < d; j++) {
                auto [x, y, z] = q.grad[i];
                Vec unit{};
                unit[j] = 1;
                auto [u, v, w] = rotate(unit, angle(m, e.nodes[i]));
                b[i * d + j] = {x * u,
                                y * v,
                                m.mesh.mode == Mode::axisymmetric ? q.n[i] * u / q.x[0] : z * w,
                                y * u + x * v,
                                z * v + y * w,
                                z * u + x * w};
            }
    }
    Tensor strain(const Model& m, const Element& e, const State& state) const {
        Tensor s{};
        int i = 0;
        for (auto n : e.nodes) {
            auto u = rotate(state.displacement[n], -angle(m, n));
            for (int a = 0; a < m.mesh.dim(); a++)
                add(s, b[i++], u[a]);
        }
        return s;
    }
};

void validate(const Model& m) {
    const auto& mesh = m.mesh;
    const size_t n = mesh.points.size();
    require(n && !mesh.cells.empty() && !m.stages.empty(), "empty model");
    require((m.frame_rad.empty() || m.frame_rad.size() == n) &&
                (m.master.empty() || m.master.size() == n),
            "bad frame or tie count");
    for (auto p : mesh.points)
        for (double x : p)
            require(std::isfinite(x), "invalid position");
    for (auto i : m.master)
        require(i < n && m.master[i] == i, "invalid periodic master");
    for (const auto& a : m.materials) {
        inverse(a.stiffness);
        for (int i = 0; i < 3; i++)
            require(std::isfinite(a.alpha[i]) && std::isfinite(a.above[i]), "invalid expansion");
        require(!a.tg_c || std::isfinite(*a.tg_c), "invalid glass transition");
        double total = 0;
        for (auto [f, t] : a.prony) {
            require(f > 0 && t > 0 && std::isfinite(t), "invalid Prony series");
            total += f;
        }
        require(total < 1, "invalid equilibrium modulus");
        if (total) {
            const auto& c = a.stiffness;
            for (int i = 0; i < 6; i++)
                for (int j = 0; j < 6; j++) {
                    double expected =
                        i < 3 && j < 3 ? c[0][1] + 2 * (i == j) * c[3][3] : (i == j) * c[3][3];
                    require(std::abs(c[i][j] - expected) < 1e-10 * c[0][0], "Prony requires isotropy");
                }
        }
    }
    size_t count = 0;
    for (const auto& e : mesh.cells) {
        require(e.material < m.materials.size() && e.birth < m.stages.size(),
                "unknown material or stage");
        auto temp = m.stages[e.birth].activation_c;
        require(temp && std::isfinite(*temp), "missing activation temperature");
        for (auto i : e.nodes)
            require(i < n && (mesh.mode != Mode::axisymmetric || mesh.points[i][0] >= 0),
                    "invalid geometry");
        require(e.nodes.size() == size_t(mesh.dim() + 1) ||
                    e.nodes.size() == size_t(mesh.dim() == 2 ? 6 : 10),
                "invalid order");
        if (e.birth) {
            const auto& prior = m.stages[e.birth - 1];
            require(prior.nodal_c.empty() && prior.temperature_c == *temp,
                    "equilibrate at bonding temperature before activation");
        }
        count += e.nodes.size();
    }
    for (auto& s : m.stages) {
        for (double x : s.nodal_c)
            require(std::isfinite(x), "invalid temperature field");
        for (double x : s.swelling)
            require(std::isfinite(x), "invalid swelling field");
        require(std::isfinite(s.temperature_c) && std::isfinite(s.hold_s) && s.hold_s >= 0 &&
                    (s.nodal_c.empty() || s.nodal_c.size() == n) &&
                    (s.swelling.empty() || s.swelling.size() == count),
                "invalid stage data");
    }
}
} // namespace

Report solve(const Model& m) try {
    validate(m);
    const auto& mesh = m.mesh;
    int d = mesh.dim();
    size_t n = mesh.points.size(), nd = n * d, band = 0;
    auto root = [&](size_t i) { return m.master.empty() ? i : m.master[i]; };
    for (const auto& e : mesh.cells)
        for (auto i : e.nodes)
            for (auto j : e.nodes)
                if (root(i) >= root(j))
                    band = std::max(band, (root(i) - root(j) + 1) * d - 1);
    std::vector<Memory> memory(mesh.cells.size() * (d + 1));
    Report report;
    State prev;
    prev.displacement.resize(n);
    // A new layer follows the already bonded surface at the same in-plane
    // location. Carry that displacement through the new thickness before
    // measuring its stress-free reference. Shared nodes never move at birth.
    std::vector<size_t> first(n, m.stages.size());
    for (auto& e : mesh.cells)
        for (auto i : e.nodes)
            first[i] = std::min(first[i], e.birth);
    for (size_t step = 0; step < m.stages.size(); step++) {
        if (step) {
            std::map<std::pair<double, double>, std::vector<size_t>> columns;
            auto column = [&](Vec v) { return std::make_pair(v[0], d == 3 ? v[1] : 0.); };
            for (size_t i = 0; i < n; i++)
                if (first[i] < step)
                    columns[column(mesh.points[i])].push_back(i);
            for (size_t i = 0; i < n; i++)
                if (first[i] == step) {
                    double best = std::numeric_limits<double>::infinity();
                    for (auto j : columns[column(mesh.points[i])]) {
                        double distance = std::abs(mesh.points[i][d - 1] - mesh.points[j][d - 1]);
                        if (distance < best) {
                            best = distance;
                            prev.displacement[i] = prev.displacement[j];
                        }
                    }
                }
        }
        const auto& stage = m.stages[step];
        detail::System k(nd, band);
        std::vector<double> rhs(nd), external(nd);
        std::vector<bool> active(n);
        std::vector<std::optional<double>> fixed(nd);
        State state;
        state.displacement.resize(n);
        state.reaction.resize(n);
        for (int pass = 0; pass < 2; pass++) {
            size_t offset = 0;
            for (size_t id = 0; id < mesh.cells.size(); id++) {
                const auto& e = mesh.cells[id];
                size_t local = offset;
                offset += e.nodes.size();
                if (e.birth > step)
                    continue;
                const auto& mat = m.materials[e.material];
                std::array<size_t, 30> dof{};
                int count = 0;
                for (auto node : e.nodes) {
                    active[root(node)] = true;
                    for (int j = 0; j < d; j++)
                        dof[count++] = root(node) * d + j;
                }
                size_t p = id * (d + 1);
                for (const auto& q : detail::quadrature(mesh, e)) {
                    auto& mem = memory[p++];
                    Basis basis(m, e, q);
                    if (!pass && step == e.birth) {
                        mem.birth = basis.strain(m, e, prev);
                        mem.overstress.resize(mat.prony.size());
                    }
                    Law law(m, e, q, step, local, mem);
                    if (!pass) {
                        Tensor b = law.reduce(law.bias);
                        for (int i = 0; i < count; i++) {
                            rhs[dof[i]] -= dot(basis.b[i], b) * q.dv;
                            Tensor cb = law.reduce(mul(law.c, basis.b[i]));
                            for (int j = 0; j < count; j++)
                                if (dof[i] <= dof[j])
                                    k.at(dof[i], dof[j]) += dot(cb, basis.b[j]) * q.dv;
                        }
                    } else {
                        Tensor strain = basis.strain(m, e, state);
                        Tensor s = law.stress(strain);
                        law.advance(mem, strain, mat);
                        state.samples.push_back({q.x, s, strain, q.dv, id});
                        for (int i = 0; i < count; i++)
                            state.reaction[e.nodes[i / d]][i % d] += dot(basis.b[i], s) * q.dv;
                    }
                }
            }
            if (pass)
                break;
            for (size_t i = 0; i < n; i++)
                if (!active[i])
                    for (int j = 0; j < d; j++)
                        fixed[i * d + j] = 0;
            auto index = [&](NodeValue bc) {
                require(bc.node < n && active[root(bc.node)] && bc.axis >= 0 && bc.axis < d &&
                            std::isfinite(bc.value),
                        "invalid boundary");
                return root(bc.node) * d + bc.axis;
            };
            for (auto bc : stage.fixed) {
                auto& v = fixed[index(bc)];
                require(!v || *v == bc.value, "conflicting support");
                v = bc.value;
            }
            for (auto bc : stage.loads) {
                rhs[index(bc)] += bc.value;
                external[bc.node * d + bc.axis] += bc.value;
            }
            auto u = k.solve(rhs, fixed);
            for (size_t i = 0; i < n; i++) {
                Vec v{};
                for (int a = 0; a < d; a++)
                    v[a] = u[root(i) * d + a];
                state.displacement[i] = rotate(v, angle(m, i));
            }
        }
        for (size_t i = 0; i < n; i++) {
            auto& r = state.reaction[i];
            for (int a = 0; a < d; a++)
                r[a] -= external[i * d + a];
            r = rotate(r, angle(m, i));
        }
        prev.displacement = state.displacement;
        report.history.push_back(std::move(state));
    }
    return report;
} catch (const std::invalid_argument& e) {
    return {e.what(), {}};
}

Sample probe(const Model& m, const State& state, size_t cell, std::array<double, 4> l) {
    validate(m);
    const auto& e = m.mesh.cells.at(cell);
    require(m.stages.size() == 1 && m.materials[e.material].prony.empty() &&
                state.displacement.size() == m.mesh.points.size(),
            "elastic probe only");
    require(std::abs(std::accumulate(l.begin(), l.end(), 0.) - 1) < 1e-12 &&
                (m.mesh.dim() == 3 || l[3] == 0),
            "invalid local coordinates");
    for (double v : l)
        require(v >= 0, "probe outside element");
    auto q = detail::shape(m.mesh, e, l, 1);
    auto strain = Basis(m, e, q).strain(m, e, state);
    size_t offset = 0;
    for (size_t i = 0; i < cell; i++)
        offset += m.mesh.cells[i].nodes.size();
    auto s = Law(m, e, q, 0, offset, {}).stress(strain);
    return {q.x, s, strain, 0, cell};
}
std::vector<size_t> elevate(Mesh& mesh) {
    std::map<std::pair<size_t, size_t>, size_t> mid;
    int d = mesh.dim(), ne = d == 2 ? 3 : 6;
    auto key = [](const Element& e, int j) {
        auto [a, b] = detail::edge[j];
        size_t i = e.nodes[a], k = e.nodes[b];
        return std::make_pair(std::min(i, k), std::max(i, k));
    };
    for (auto& e : mesh.cells) {
        require(e.nodes.size() == size_t(d + 1), "linear cells required");
        for (int j = 0; j < ne; j++)
            mid[key(e, j)] = 0;
    }
    std::vector<size_t> map;
    std::vector<Vec> points;
    auto it = mid.begin();
    for (size_t i = 0; i < mesh.points.size(); i++) {
        map.push_back(points.size());
        points.push_back(mesh.points[i]);
        while (it != mid.end() && it->first.first == i) {
            Vec v = mesh.points.at(it->first.second);
            for (int j = 0; j < 3; j++)
                v[j] = (v[j] + mesh.points[i][j]) / 2;
            it->second = points.size();
            points.push_back(v);
            ++it;
        }
    }
    for (auto& e : mesh.cells) {
        for (int j = 0; j < ne; j++)
            e.nodes.push_back(mid.at(key(e, j)));
        for (int j = 0; j <= d; j++)
            e.nodes[j] = map.at(e.nodes[j]);
    }
    mesh.points = std::move(points);
    return map;
}
namespace {
void quad(Mesh& mesh, size_t a, size_t b, size_t c, size_t d, Layer layer) {
    mesh.cells.push_back({{a, b, c}, layer.material, layer.birth});
    mesh.cells.push_back({{a, c, d}, layer.material, layer.birth});
}
Mesh section(double span, const std::vector<Layer>& layers, int nx, int ny, std::vector<double> widths) {
    require(nx > 0 && ny > 0 && span > 0 && !layers.empty() && double(nx) * ny * layers.size() < 2000000,
            "invalid section");
    Mesh mesh;
    // Keep only nodes incident to solid cells at the die and bump shoulders.
    std::map<std::pair<int, size_t>, size_t> ids;
    auto node = [&](int i, size_t j, double y) {
        auto [it, added] = ids.emplace(std::make_pair(i, j), mesh.points.size());
        if (added)
            mesh.points.push_back({i * span / nx, y, 0});
        return it->second;
    };
    for (int i = 0; i < nx; i++) {
        double y = 0;
        for (size_t k = 0; k < layers.size(); k++) {
            auto l = layers[k];
            require(l.thickness > 0 && widths[k] > 0 && widths[k] <= span, "invalid layer");
            if (std::abs((2. * i + 1 - nx) * span / nx) <= widths[k]) {
                for (int j = 0; j < ny; j++) {
                    size_t row = k * ny + j;
                    double lo = y + l.thickness * j / ny, hi = y + l.thickness * (j + 1) / ny;
                    size_t a = node(i, row, lo), b = node(i + 1, row, lo), c = node(i + 1, row + 1, hi),
                           d = node(i, row + 1, hi);
                    quad(mesh, a, b, c, d, l);
                }
            }
            y += l.thickness;
        }
    }
    for (double w : widths)
        require(w * nx >= span, "feature narrower than mesh");
    return mesh;
}
} // namespace
Mesh stack(double span, const std::vector<Layer>& ls, int x, int y) {
    return section(span, ls, x, y, std::vector<double>(ls.size(), span));
}
Mesh die_underfill(double span, double width, Layer s, Layer u, Layer d, int x, int y) {
    return section(span, {s, u, d}, x, y, {span, width, width});
}
Mesh bump(double span, double width, Layer l, Layer b, Layer t, int x, int y) {
    return section(span, {l, b, t}, x, y, {span, width, span});
}
Model via(double bore, double metal, double outer, double height, int nr, int nz, int sectors,
          Material cu, Material host, double t0, double t) {
    require(bore >= 0 && metal > bore && outer > metal && height > 0 && nr > 0 && nz > 0 &&
                double(nr) * nz < 200000 && (sectors == 0 || sectors >= 3),
            "invalid via");
    Model m;
    auto& mesh = m.mesh;
    mesh.mode = sectors ? Mode::solid : Mode::axisymmetric;
    m.materials = {cu, host};
    Stage stage;
    stage.activation_c = t0;
    stage.temperature_c = t;
    std::vector<std::array<size_t, 2>> row;
    for (int i = 0; i <= 2 * nr; i++) {
        double r = i <= nr ? bore + (metal - bore) * i / nr : metal + (outer - metal) * (i - nr) / nr;
        for (int j = 0; j <= nz; j++) {
            double z = height * j / nz;
            size_t a = mesh.points.size();
            row.push_back({a, a});
            if (!sectors)
                mesh.points.push_back({r, z, 0});
            else
                for (int side = 0; side <= (r > 0 ? 1 : 0); side++) {
                    double theta = side * 2 * pi / sectors;
                    mesh.points.push_back({r * std::cos(theta), r * std::sin(theta), z});
                    m.frame_rad.push_back(theta);
                    m.master.push_back(a);
                    row.back()[side] = a + side;
                }
            if (!j)
                stage.fixed.push_back({a, mesh.dim() - 1, 0});
            if (!r)
                stage.fixed.push_back({a, 0, 0});
            if (sectors)
                stage.fixed.push_back({a, 1, 0}); // cyclic mirror symmetry
            if (i && j) {
                size_t h = row.size() - 1;
                auto A = row[h - nz - 2], B = row[h - 1], C = row[h], D = row[h - nz - 1];
                size_t material = i <= nr ? 0 : 1;
                if (!sectors)
                    quad(mesh, A[0], B[0], C[0], D[0], {0, material});
                else {
                    auto tet = [&](size_t x, size_t y, size_t z0, size_t w) {
                        if (x != y && y != z0 && z0 != w)
                            mesh.cells.push_back({{x, y, z0, w}, material});
                    };
                    tet(A[0], B[0], C[0], C[1]);
                    tet(A[0], B[0], B[1], C[1]);
                    tet(A[0], A[1], B[1], C[1]);
                    tet(A[0], A[1], D[1], C[1]);
                    tet(A[0], D[0], D[1], C[1]);
                    tet(A[0], D[0], C[0], C[1]);
                }
            }
        }
    }
    m.stages.push_back(stage);
    return m;
}
std::optional<Ring> ring(const Model& m, const State& state, double lo, double hi, double offset) {
    if (m.mesh.points.empty() || m.mesh.mode == Mode::plane_stress || m.mesh.mode == Mode::plane_strain)
        return {};
    bool solid = m.mesh.mode == Mode::solid;
    int axis = solid ? 2 : 1;
    double top = 0;
    for (auto x : m.mesh.points)
        top = std::max(top, x[axis]);
    double weight = 0, sr = 0, sh = 0;
    if (!(offset > 0 && lo > 0 && hi > lo) || state.displacement.size() != m.mesh.points.size())
        return {};
    for (auto& q : state.samples) {
        auto p = q.position;
        double r = solid ? std::hypot(p[0], p[1]) : p[0];
        if (r < lo || r > hi || p[axis] < offset || p[axis] > top - offset)
            continue;
        auto s = q.stress;
        double radial =
            solid ? (p[0] * p[0] * s[0] + p[1] * p[1] * s[1] + 2 * p[0] * p[1] * s[3]) / (r * r) : s[0];
        sr += radial * q.volume;
        sh += (s[0] + s[solid ? 1 : 2] - radial) * q.volume;
        weight += q.volume;
    }
    if (!(weight > 0))
        return {};
    // Average top displacements along each rim, independent of numbering.
    std::map<double, std::pair<double, int>> rim;
    for (size_t i = 0; i < m.mesh.points.size(); i++) {
        auto p = m.mesh.points[i];
        if (p[axis] != top)
            continue;
        auto& entry = rim[solid ? std::hypot(p[0], p[1]) : p[0]];
        entry.first += state.displacement[i][axis];
        ++entry.second;
    }
    if (rim.size() < 2)
        return {};
    auto average = [](auto entry) { return entry.first / entry.second; };
    return Ring{sr / weight, sh / weight, average(rim.begin()->second) - average(rim.rbegin()->second)};
}
double bow(const State& s, size_t l, size_t mid, size_t r) {
    return s.displacement.at(mid)[1] - .5 * (s.displacement.at(l)[1] + s.displacement.at(r)[1]);
}
} // namespace kr::fem
