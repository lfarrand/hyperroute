// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/enclosure_gasket_mount_fem.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr::fem {
namespace {
using detail::require;
using std::numbers::pi;
double clearance(const Contact& c) {
    require(c.frictionless && c.clearance_mm && c.tolerance_mm && *c.tolerance_mm >= 0 &&
                *c.clearance_mm >= *c.tolerance_mm && std::isfinite(*c.clearance_mm),
            "declare contact and tolerances");
    return *c.clearance_mm - *c.tolerance_mm;
}
void measured(const std::vector<std::array<double, 2>>& data) {
    require(data.size() >= 2 && data[0][0] == 0 && data[0][1] == 0, "missing measured curve");
    for (size_t i = 1; i < data.size(); i++)
        for (int j = 0; j < 2; j++)
            require(data[i][j] > data[i - 1][j] && std::isfinite(data[i][j]), "invalid measured curve");
}
// Compressible Mooney-Rivlin density with logarithmic volumetric penalty.
// Principal nominal stresses and their consistent tangent.
struct Response {
    Vec p{};
    std::array<Vec, 3> h{};
    Response(const Rubber& law, Vec l) {
        for (double v : l)
            require(v > 0 && std::isfinite(v), "inverted rubber element");
        double k = law.bulk_mpa, a = 2 * law.c10, b = 2 * law.c01;
        double v = k * std::log(l[0] * l[1] * l[2]) - a - 2 * b;
        for (int i = 0; i < 3; i++) {
            double g = a;
            for (int j = 0; j < 3; j++)
                if (j != i)
                    g += b * l[j] * l[j];
            p[i] = l[i] * g + v / l[i];
            for (int j = 0; j < 3; j++)
                h[i][j] = i == j ? g + (k - v) / (l[i] * l[i]) : 2 * b * l[i] * l[j] + k / (l[i] * l[j]);
        }
    }
};
void check_fit(const Rubber& law) {
    measured(law.curve);
    require(law.c10 > 0 && law.c01 >= 0 && law.bulk_mpa > 0 && law.fit_tolerance > 0 &&
                law.fit_tolerance < 1,
            "invalid rubber law");
    for (auto [strain, pressure] : law.curve) {
        if (!strain)
            continue;
        double lo = 1, hi = 1 / std::sqrt(1 - strain);
        for (int i = 0; i < 60; i++) {
            double x = (lo + hi) / 2;
            if (Response(law, {x, 1 - strain, x}).p[0] > 0)
                hi = x;
            else
                lo = x;
        }
        double predicted = -Response(law, {lo, 1 - strain, lo}).p[1];
        require(std::abs(predicted - pressure) <= law.fit_tolerance * pressure,
                "curve outside fit tolerance");
    }
}
Squeeze compress(const Gasket& g, double travel, double gap) {
    const bool ring = g.inner_radius.has_value();
    const double start = ring ? *g.inner_radius : -g.width / 2, end = start + g.width;
    const size_t n = g.divisions;
    double dz = std::max(0., travel) / g.thickness, dx = g.width / n;
    require(std::isfinite(travel) && dz <= g.rubber.curve.back()[0] && dz < 1,
            "outside compression data");
    std::vector<double> u(n + 1 + !ring);
    const double area = ring ? pi * (end * end - start * start) : g.width * g.depth;
    for (int iter = 0; iter < 64; iter++) {
        detail::System tangent(u.size(), u.size() - 1);
        std::vector<double> residual(u.size());
        double force = 0;
        for (size_t i = 0; i < n; i++) {
            double r = start + (i + .5) * dx;
            double dv = dx * g.thickness * (ring ? 2 * pi * r : g.depth);
            Vec l{1 + (u[i + 1] - u[i]) / dx, 1 - dz,
                  1 + (ring ? (u[i] + u[i + 1]) / (2 * r) : u.back())};
            Response s(g.rubber, l);
            force -= s.p[1] * dv / g.thickness;
            for (size_t a = 0; a < (ring ? 2u : 3u); a++) {
                size_t x = a == 2 ? n + 1 : i + a;
                double dr = a == 2 ? 0 : (a ? 1. : -1.) / dx, dt = ring ? .5 / r : double(a == 2);
                residual[x] -= dv * (s.p[0] * dr + s.p[2] * dt);
                for (size_t b = a; b < (ring ? 2u : 3u); b++) {
                    size_t y = b == 2 ? n + 1 : i + b;
                    double er = b == 2 ? 0 : (b ? 1. : -1.) / dx, et = ring ? .5 / r : double(b == 2);
                    tangent.at(x, y) += dv * (dr * (s.h[0][0] * er + s.h[0][2] * et) +
                                              dt * (s.h[2][0] * er + s.h[2][2] * et));
                }
            }
        }
        std::vector<std::optional<double>> fixed(u.size());
        if (!ring)
            fixed[n / 2] = 0;
        if (u[0] <= -gap && residual[0] <= 0)
            fixed[0] = 0;
        if (u[n] >= gap && residual[n] >= 0)
            fixed[n] = 0;
        auto du = tangent.solve(residual, fixed);
        // Resolve the Newton direction with newly contacted walls pinned.
        for (int hit = 0; hit < 2; hit++) {
            if (u[0] + du[0] < -gap)
                fixed[0] = -gap - u[0];
            if (u[n] + du[n] > gap)
                fixed[n] = gap - u[n];
            du = tangent.solve(residual, fixed);
        }
        double change = 0;
        for (size_t i = 0; i < u.size(); i++) {
            u[i] += du[i];
            change = std::max(change, std::abs(du[i]));
        }
        u[0] = std::max(-gap, u[0]);
        u[n] = std::min(gap, u[n]);
        if (change < 1e-12 * std::min(g.width, 1.)) {
            double wall = std::min(gap + u[0], gap - u[n]);
            require(std::isfinite(force) && force >= -1e-8, "invalid lid reaction");
            return {std::max(0., -travel), wall, std::max(0., force), std::max(0., -wall),
                    std::max(0., force) / area};
        }
    }
    throw std::invalid_argument("contact iteration did not converge");
}
double modulus(const std::vector<std::array<double, 2>>& curve) {
    measured(curve);
    double e = curve.back()[1] / curve.back()[0];
    for (auto [x, y] : curve)
        require(std::abs(x * e - y) <= .03 * y, "nonlinear bearing data");
    return e;
}
// Upper half, symmetry along y=0. In-plane bearing fixes the outer arc.
// Remote tension uses the exact uniaxial far-field traction instead.
Bearing mount_solve(const Mount& p, double travel, double gap) {
    bool tension = p.remote_mpa.has_value();
    Model model;
    auto& mesh = model.mesh;
    mesh.depth_mm = p.thickness;
    for (auto curve : {&p.reinforcement, &p.laminate}) {
        Material a;
        a.stiffness = isotropic(modulus(*curve), p.poisson);
        model.materials.push_back(a);
    }
    int nr = p.radial, na = p.angular;
    Stage stage;
    stage.activation_c = 0;
    size_t target = 0;
    double fraction = 0;
    auto radius = [&](int j) {
        int mid = nr / 2;
        return j <= mid ? std::lerp(p.hole_radius, p.reinforced_radius, double(j) / mid)
                        : p.reinforced_radius * std::pow(p.outer_radius / p.reinforced_radius,
                                                         double(j - mid) / (nr - mid));
    };
    double sample = p.hole_radius + p.offset;
    for (int i = 0; i <= na; i++) {
        double theta = pi * i / na;
        for (int j = 0; j <= nr; j++) {
            double r = radius(j);
            size_t a = mesh.points.size();
            mesh.points.push_back({r * std::cos(theta), r * std::sin(theta), 0});
            if (i && j) {
                size_t b = a - nr - 2, material = j <= nr / 2 ? 0 : 1;
                if (i == (tension ? na / 2 + 1 : 1) && radius(j - 1) <= sample && sample < r) {
                    target = mesh.cells.size();
                    fraction = (sample - radius(j - 1)) / (r - radius(j - 1));
                }
                mesh.cells.push_back({{b, b + 1, a}, material});
                mesh.cells.push_back({{b, a, a - 1}, material});
            }
        }
    }
    // Quadratic interpolation of circular edges; preserve their radii.
    elevate(mesh);
    model.frame_rad.resize(mesh.points.size());
    std::vector<size_t> bore;
    for (auto& e : mesh.cells)
        for (int j = 0; j < 3; j++) {
            auto a = mesh.points[e.nodes[j]], b = mesh.points[e.nodes[(j + 1) % 3]];
            auto& mid = mesh.points[e.nodes[j + 3]];
            double ra = std::hypot(a[0], a[1]), rb = std::hypot(b[0], b[1]);
            double factor = (ra + rb) / 2 / std::hypot(mid[0], mid[1]);
            mid[0] *= factor;
            mid[1] *= factor;
        }
    for (size_t i = 0; i < mesh.points.size(); i++) {
        auto [x, y, z] = mesh.points[i];
        double theta = std::atan2(y, x), r = std::hypot(x, y);
        model.frame_rad[i] = theta;
        if (std::abs(r - p.hole_radius) < 1e-9 * p.hole_radius)
            bore.push_back(i);
        bool symmetry = y < 1e-12 * r;
        if (symmetry)
            stage.fixed.push_back({i, 1, 0});
        if (std::abs(r - p.outer_radius) > 1e-10 * r)
            continue;
        if (!tension) {
            stage.fixed.push_back({i, 0, 0});
            if (!symmetry)
                stage.fixed.push_back({i, 1, 0});
        } else {
            // Fix rigid translation at the transverse symmetry point.
            if (std::abs(x) < 1e-12 * r)
                stage.fixed.push_back({i, 1, 0});
            // Simpson weights on each outer arc.
            bool midpoint = std::abs(theta * na / pi - std::round(theta * na / pi)) > .25;
            double weight = symmetry ? 1. : midpoint ? 4. : 2.;
            double f = *p.remote_mpa * p.thickness * r * pi / na * std::cos(theta) * weight / 6;
            stage.loads.push_back({i, 0, f * std::cos(theta)});
            stage.loads.push_back({i, 1, -f * std::sin(theta)});
        }
    }

    std::vector<bool> contact(mesh.points.size());
    auto limit = [&](size_t i) { return travel * std::cos(model.frame_rad[i]) - gap; };
    for (auto i : bore)
        contact[i] = !tension && limit(i) > 0;
    for (int iter = 0; iter < 40; iter++) {
        model.stages = {stage};
        for (auto i : bore)
            if (contact[i])
                model.stages[0].fixed.push_back({i, 0, limit(i)});
        auto report = solve(model);
        require(report.unassessed.empty(), "bearing solve failed");
        auto& s = report.history.front();
        bool changed = false;
        double force = 0;
        if (!tension)
            for (auto i : bore) {
                double c = std::cos(model.frame_rad[i]), sn = std::sin(model.frame_rad[i]);
                auto radial = [&](Vec v) { return v[0] * c + v[1] * sn; };
                double reaction = radial(s.reaction[i]);
                if (contact[i])
                    force += 2 * reaction * c;
                if (contact[i] ? reaction < -1e-9 : radial(s.displacement[i]) < limit(i) - 1e-12) {
                    changed = true;
                    contact[i] = !contact[i];
                }
            }
        if (changed)
            continue;
        auto q = probe(model, s, target, {1 - fraction, fraction, 0, 0});
        double nominal = tension ? *p.remote_mpa : force / (2 * p.hole_radius * p.thickness);
        auto& data = mesh.cells[target].material ? p.laminate : p.reinforcement;
        require(std::abs(q.strain[0]) <= data.back()[0], "sample outside measured range");
        return {{},          force,       travel,
                q.stress[0], q.strain[0], nominal ? std::abs(q.stress[0] / nominal) : 0};
    }
    throw std::invalid_argument("bearing active set did not converge");
}
} // namespace
GasketReport squeeze(const Gasket& g) try {
    double gap = clearance(g.wall);
    check_fit(g.rubber);
    require(g.thickness > 0 && g.width > 0 && (g.inner_radius ? *g.inner_radius > gap : g.depth > 0) &&
                g.divisions >= 2 && g.divisions <= 256 && g.divisions % 2 == 0 && !g.travel.empty(),
            "invalid groove");
    GasketReport r;
    for (double travel : g.travel)
        r.path.push_back(compress(g, travel, gap));
    return r;
} catch (const std::invalid_argument& e) {
    return {e.what(), {}};
}
Bearing bearing(const Mount& p) try {
    double gap = clearance(p.pin);
    require(std::isfinite(p.bearing_mm.value_or(0)) && std::isfinite(p.preload_n.value_or(0)) &&
                std::isfinite(p.remote_mpa.value_or(0)),
            "nonfinite mount load");
    require(p.hole_radius > 0 && p.reinforced_radius > p.hole_radius &&
                p.outer_radius > p.reinforced_radius && p.thickness > 0 && p.offset > 0 &&
                p.offset + p.hole_radius < p.outer_radius && p.radial >= 4 && p.radial <= 64 &&
                p.angular >= 8 && p.angular <= 256 && p.angular % 2 == 0,
            "invalid mounting hole");
    require(int(bool(p.remote_mpa)) + bool(p.preload_n) + bool(p.bearing_mm) == 1 &&
                p.remote_mpa.value_or(1) > 0 && p.bearing_mm.value_or(0) >= 0 &&
                p.preload_n.value_or(1) > 0,
            "declare one positive load");
    if (!p.preload_n)
        return mount_solve(p, p.bearing_mm.value_or(0), gap);
    // For zero clearance, the active set is invariant under positive scaling.
    double lo = gap, hi = gap + p.hole_radius * 1e-5;
    double upper = 0;
    for (int i = 0; i < 36; i++) {
        auto b = mount_solve(p, hi, gap);
        require(b.force_n > 0, "pin did not engage");
        if (std::abs(b.force_n - *p.preload_n) <= 1e-6 * *p.preload_n)
            return b;
        double estimate = gap + (hi - gap) * *p.preload_n / b.force_n;
        if (b.force_n < *p.preload_n)
            lo = hi;
        else
            upper = hi;
        hi = upper > 0 && (estimate <= lo || estimate >= upper) ? (lo + upper) / 2 : estimate;
    }
    throw std::invalid_argument("preload did not converge");
} catch (const std::invalid_argument& e) {
    return {e.what()};
}
} // namespace kr::fem
