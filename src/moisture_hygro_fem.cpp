// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/moisture_hygro_fem.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr::fem {
namespace {
using detail::require;
bool unit(double w) {
    return w >= 0 && w <= 1;
}
double diffusivity(const Sorption& a, double t) {
    auto hi = a.diffusivity.lower_bound(t);
    require(hi != a.diffusivity.end() && (hi->first == t || hi != a.diffusivity.begin()),
            "missing D(T)");
    if (hi->first == t)
        return hi->second;
    auto lo = std::prev(hi);
    return std::lerp(lo->second, hi->second, (t - lo->first) / (hi->first - lo->first));
}
struct Boundary {
    size_t count = 0, material = 0;
};
using Face = std::vector<size_t>;
using Faces = std::map<Face, Boundary>;
struct Operator {
    detail::System k;
    std::vector<double> capacity, robin, source;
    std::vector<std::optional<double>> fixed;
    size_t width;
    Operator(size_t n, size_t band)
        : k(n, band), capacity(n), robin(n), source(n), fixed(n), width(band) {}
    void assemble(const Moisture& m, const Climate& step) {
        const auto& mesh = m.mesh;
        Faces faces;
        for (const auto& e : mesh.cells) {
            const auto& a = m.materials[e.material];
            double d = diffusivity(a, step.temperature_c);
            for (auto& q : detail::quadrature(mesh, e)) {
                double volume = q.dv * *a.saturation;
                for (int i = 0; i < q.count; i++) {
                    auto x = e.nodes[i];
                    capacity[x] += volume * q.n[i];
                    for (int j = i + 1; j < q.count; j++)
                        k.at(x, e.nodes[j]) += volume * d *
                                               std::inner_product(q.grad[i].begin(), q.grad[i].end(),
                                                                  q.grad[j].begin(), 0.);
                }
            }
            for (size_t j = 0; j < e.nodes.size(); j++) {
                auto face = e.nodes;
                face.erase(face.begin() + j);
                std::sort(face.begin(), face.end());
                auto& f = faces[face];
                f.count++;
                f.material = e.material;
            }
        }
        // Symmetric edge diffusion on obtuse meshes. Preserve row sums,
        // and hence sealed mass, while enforcing a discrete maximum principle.
        for (size_t i = 0; i < capacity.size(); i++) {
            require(capacity[i] > 0, "unused node");
            for (size_t j = i + 1; j <= i + width && j < capacity.size(); j++) {
                double& v = k.at(i, j);
                v = std::min(0., v);
                k.at(i, i) -= v;
                k.at(j, j) -= v;
            }
        }
        for (auto& bc : step.surfaces) {
            auto f = bc.nodes;
            std::sort(f.begin(), f.end());
            auto it = faces.find(f);
            require(it != faces.end() && it->second.count == 1 && unit(bc.ambient),
                    "invalid or repeated boundary face");
            double sat = *m.materials[it->second.material].saturation;
            faces.erase(it);
            if (bc.type == Exposure::sealed)
                continue;
            if (bc.type == Exposure::saturation) {
                for (auto x : f) {
                    require(!fixed[x] || *fixed[x] == bc.ambient, "conflicting surface wetness");
                    fixed[x] = bc.ambient;
                }
                continue;
            }
            require(bc.transfer_mm_s > 0 && std::isfinite(bc.transfer_mm_s),
                    "invalid transfer coefficient");
            Vec a = mesh.points[f[0]], b = mesh.points[f[1]];
            double area = std::hypot(a[0] - b[0], a[1] - b[1]) * mesh.depth_mm;
            if (f.size() == 3) {
                auto c = mesh.points[f[2]];
                for (int j = 0; j < 3; j++) {
                    b[j] -= a[j];
                    c[j] -= a[j];
                }
                area = std::hypot(b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2],
                                  b[0] * c[1] - b[1] * c[0]) *
                       .5;
            }
            for (auto x : f) {
                double w = area / f.size();
                if (mesh.mode == Mode::axisymmetric)
                    w = std::numbers::pi * std::hypot(a[0] - b[0], a[1] - b[1]) *
                        (a[0] + b[0] + mesh.points[x][0]) / 3;
                double h = w * sat * bc.transfer_mm_s;
                robin[x] += h;
                source[x] += h * bc.ambient;
            }
        }
    }
    std::vector<double> advance(const std::vector<double>& w, const std::vector<double>& old, double dt,
                                bool second) const {
        auto a = k;
        auto rhs = source;
        for (size_t i = 0; i < w.size(); i++) {
            a.at(i, i) += robin[i] + capacity[i] * (second ? 1.5 : 1) / dt;
            rhs[i] += capacity[i] * (second ? 2 * w[i] - .5 * old[i] : w[i]) / dt;
        }
        return a.solve(rhs, fixed);
    }
    double flux(const std::vector<double>& w, const std::vector<double>& prev,
                const std::vector<double>& old, double dt, bool second) const {
        double sum = 0;
        for (size_t i = 0; i < w.size(); i++) {
            if (!fixed[i])
                sum += source[i] - robin[i] * w[i];
            else {
                sum += capacity[i] *
                       ((w[i] - prev[i]) + (second ? .5 * (w[i] - 2 * prev[i] + old[i]) : 0)) / dt;
                for (size_t j = i > width ? i - width : 0; j <= i + width && j < w.size(); j++) {
                    // Recover Dirichlet flux from the unmodified diffusion operator.
                    // Use a symmetric accessor on the stored upper triangle.
                    sum += k.at(i, j) * w[j];
                }
            }
        }
        return sum;
    }
};
} // namespace
MoistureReport diffuse(const Moisture& m) try {
    const auto& mesh = m.mesh;
    size_t n = mesh.points.size(), band = 0;
    require(n && !mesh.cells.empty() && !m.schedule.empty() && unit(m.reference_w),
            "missing mesh or climate");
    for (auto& a : m.materials) {
        require(a.saturation && *a.saturation > 0 && std::isfinite(*a.saturation) && a.beta &&
                    std::isfinite(*a.beta),
                "missing saturation or beta");
        for (auto [t, d] : a.diffusivity)
            require(std::isfinite(t) && std::isfinite(d) && d > 0, "invalid D(T)");
    }
    for (auto& e : mesh.cells) {
        require(e.nodes.size() == size_t(mesh.dim() + 1) && e.material < m.materials.size(),
                "linear simplex and measured data required");
        for (auto i : e.nodes)
            require(i < n && (mesh.mode != Mode::axisymmetric || mesh.points[i][0] >= 0),
                    "invalid diffusion geometry");
        auto [a, b] = std::minmax_element(e.nodes.begin(), e.nodes.end());

        band = std::max(band, *b - *a);
    }
    auto w = m.initial;
    if (w.empty())
        w.resize(n);
    require(w.size() == n && std::all_of(w.begin(), w.end(), unit), "invalid initial wetness");
    MoistureReport out;
    double exchange = 0, time = 0;
    for (auto& step : m.schedule) {
        require(step.seconds > 0 && std::isfinite(step.seconds) && std::isfinite(step.temperature_c) &&
                    step.steps > 0,
                "invalid climate");
        Operator op(n, band);
        op.assemble(m, step);
        double dt = step.seconds / step.steps, last = 0;
        std::vector<double> old;
        for (int j = 0; j < step.steps; j++) {
            bool second = m.bdf2 && j;
            auto next = op.advance(w, old, dt, second);
            // Restart with BE at stage boundaries and if BDF2 overshoots.
            if (second && !std::all_of(next.begin(), next.end(), unit)) {
                second = false;
                next = op.advance(w, old, dt, false);
            }
            for (double& v : next) {
                require(v >= -1e-10 && v <= 1 + 1e-10, "wetness out of range");
                v = std::clamp(v, 0., 1.);
            }
            double inward = dt * op.flux(next, w, old, dt, second);
            last = second ? (2 * inward + last) / 3 : inward;
            exchange += last;
            time += dt;
            old = std::move(w);
            w = std::move(next);
            Uptake u;
            u.seconds = time;
            u.exchange = exchange;
            u.wetness = w;
            u.mass = std::inner_product(w.begin(), w.end(), op.capacity.begin(), 0.);
            for (auto& e : mesh.cells) {
                const auto& a = m.materials[e.material];
                for (auto x : e.nodes) {
                    u.concentration.push_back(*a.saturation * w[x]);
                    u.swelling.push_back(*a.beta * *a.saturation * (w[x] - m.reference_w));
                }
            }
            out.history.push_back(std::move(u));
        }
    }
    return out;
} catch (const std::invalid_argument& e) {
    return {e.what(), {}};
}
Report hygrothermal(const Moisture& m, std::vector<Material> materials, Stage stage) {
    auto r = diffuse(m);
    if (!r.unassessed.empty())
        return {r.unassessed, {}};
    stage.swelling = std::move(r.history.back().swelling);
    stage.temperature_c = m.schedule.back().temperature_c;
    stage.nodal_c.clear();
    Model model;
    model.mesh = m.mesh;
    model.materials = std::move(materials);
    model.stages.push_back(std::move(stage));
    return solve(model);
}
} // namespace kr::fem
