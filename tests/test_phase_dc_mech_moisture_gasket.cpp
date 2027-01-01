// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/package_micromech_fem.hpp"
#include <catch2/catch_test_macros.hpp>
#include "kr/moisture_hygro_fem.hpp"
#include "kr/enclosure_gasket_mount_fem.hpp"
#include <algorithm>
#include <future>
#include <cmath>
#include <numbers>
#include <numeric>
using namespace kr::fem;
namespace {
constexpr double pi = std::numbers::pi;
Material elastic(double e = 210000, double nu = .3, double cte = 0) {
    Material a;
    a.stiffness = isotropic(e, nu);
    a.alpha.fill(cte);
    return a;
}
Model single(Mesh mesh, Material material = elastic()) {
    Model m;
    m.mesh = std::move(mesh);
    m.materials = {material};
    m.stages.resize(1);
    m.stages[0].activation_c = 0;
    return m;
}
State solved(const Model& model) {
    auto r = solve(model);
    INFO(r.unassessed);
    REQUIRE(r.unassessed.empty());
    return std::move(r.history.back());
}
bool near(double v, double ref, double tol) {
    return std::abs(v - ref) <= std::abs(ref) * tol;
}
void face(Mesh& mesh, size_t a, size_t b, size_t c, size_t d) {
    mesh.cells.push_back({{a, b, c}});
    mesh.cells.push_back({{a, c, d}});
}
// NAFEMS TNSB LE1 and LE10. Map the midside nodes onto the ellipses.
// Benchmark coordinates are in m. Use consistent MPa and MN here.
Model ellipse(int na, int nr, int nz, bool quadratic) {
    auto m = single({});
    auto& mesh = m.mesh;
    auto& stage = m.stages.front();
    mesh.mode = nz ? Mode::solid : Mode::plane_stress;
    mesh.depth_mm = .1;
    for (int i = 0; i <= na; i++)
        for (int j = 0; j <= nr; j++)
            for (int k = 0; k <= nz; k++) {
                size_t a = mesh.points.size(), r = nz + 1, t = (nr + 1) * r;
                // Grade the linear grid toward D, with body diagonals from the loaded face.
                auto coord = [&](double x) { return nz && quadratic ? x : std::pow(x, 1.5); };
                double z = 0;
                if (nz)
                    z = quadratic     ? .6 * k / nz
                        : k <= nz / 2 ? .6 - .3 * coord(2. * k / nz)
                                      : .6 * (nz - k) / nz;
                mesh.points.push_back({coord(double(i) / na), coord(double(j) / nr), z});
                if (!i || !j)
                    continue;
                if (!nz)
                    face(mesh, a - r - t, a - t, a, a - r);
                else if (k) {
                    size_t v = a - r - t - 1;
                    for (auto [x, y, dz] : std::array<std::array<size_t, 3>, 6>{
                             {{t, r, 1}, {r, t, 1}, {1, r, t}, {r, 1, t}, {t, 1, r}, {1, t, r}}})
                        mesh.cells.push_back({{v, v + x, v + x + y, v + x + y + dz}});
                }
            }
    if (quadratic)
        elevate(mesh);
    for (size_t i = 0; i < mesh.points.size(); i++) {
        auto [u, v, z] = mesh.points[i];
        if (u == 1 || (nz && v == 1))
            stage.fixed.push_back({i, 0, 0});
        if (u == 0 || (nz && v == 1))
            stage.fixed.push_back({i, 1, 0});
        if (nz && v == 1 && z == .3)
            stage.fixed.push_back({i, 2, 0});

        mesh.points[i] = {(2 + 1.25 * v) * std::cos(u * pi / 2), (1 + 1.75 * v) * std::sin(u * pi / 2),
                          z};
        if (!nz && v == 1) {
            double f = 0;
            for (int j = 0; j < na; j++) {
                double a = std::pow(double(j) / na, 1.5), b = std::pow(double(j + 1) / na, 1.5);
                if (u == a || u == b)
                    f += (b - a) * (quadratic ? 1. / 6 : .5);
                if (u > a && u < b)
                    f += (b - a) * 2 / 3;
            }
            f *= pi / 2;
            stage.loads.push_back({i, 0, f * 2.75 * std::cos(u * pi / 2)});
            stage.loads.push_back({i, 1, f * 3.25 * std::sin(u * pi / 2)});
        }
    }
    if (nz)
        for (auto& e : mesh.cells) {
            std::vector<size_t> top;
            for (auto n : e.nodes)
                if (mesh.points[n][2] == .6)
                    top.push_back(n);
            if (top.size() != (quadratic ? 6 : 3))
                continue;
            if (quadratic) {
                // Loaded tet face (1,2,3). Integrate the quadratic surface
                // Jacobian and shape functions in the same reference triangle.
                std::swap(top[4], top[5]);
                Mesh surface;
                for (auto x : top)
                    surface.points.push_back(mesh.points[x]);
                for (auto q : detail::quadrature(surface, {{0, 1, 2, 3, 4, 5}}))
                    for (int j = 0; j < 6; j++)
                        stage.loads.push_back({top[j], 2, -q.dv * q.n[j]});
                continue;
            }
            auto a = mesh.points[top[0]], b = mesh.points[top[1]], c = mesh.points[top[2]];
            double f = -std::abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 6;
            for (size_t j = top.size() - 3; j < top.size(); j++)
                stage.loads.push_back({top[j], 2, f});
        }
    return m;
}
double corner(const Model& m, size_t vertex, int axis) {
    auto s = solved(m);
    double value = 0;
    int n = 0;
    for (size_t i = 0; i < m.mesh.cells.size(); i++)
        for (int j = 0; j <= m.mesh.dim(); j++)
            if (m.mesh.cells[i].nodes[j] == vertex) {
                std::array<double, 4> l{};
                l[j] = 1;
                double stress = probe(m, s, i, l).stress[axis];
                value += stress;
                ++n;
            }
    return value / n;
}
double le11(int n, bool quadratic) {
    auto m = single({}, elastic(210000, .3, 2.3e-4));
    auto& mesh = m.mesh;
    auto& stage = m.stages[0];
    mesh.mode = Mode::axisymmetric;
    for (int i = 0; i <= 5 * n; i++)
        for (int j = 0; j <= n; j++) {
            size_t a = mesh.points.size();
            mesh.points.push_back(
                {!quadratic && i < 2 * n ? 2 * std::pow(.5 * i / n, 1.5) : double(i) / n,
                 quadratic ? double(j) / n : std::pow(double(j) / n, 1.5), 0});
            if (i && j)
                face(mesh, a - n - 2, a - n - 1, a, a - 1);
        }
    if (quadratic)
        elevate(mesh);
    for (size_t i = 0; i < mesh.points.size(); i++) {
        auto [u, v, z] = mesh.points[i];
        if (u == 0 || u == 5)
            stage.fixed.push_back({i, 1, 0});
        double r = 1 + .4 * v, theta = (1 - v) * pi / 4 + v * pi / 6;
        if (u <= 2) {
            z = r * std::sin(theta * u / 2);
            r *= std::cos(theta * u / 2);
        } else {
            double t = std::min(1., (u - 2) / 2);
            z = r * std::sin(theta) * (1 - t) + 1.39 * t + .4 * std::max(0., u - 4);
            r = r * std::cos(theta) * (1 - t) + t * (std::sqrt(.5) * (1 - v) + v);
        }
        mesh.points[i] = {r, z, 0};
        stage.nodal_c.push_back(r + z);
    }
    return corner(m, 0, 1);
}
} // namespace
TEST_CASE("NAFEMS LE1, LE10, LE11", "[nafems]") {
    SECTION("LE1") {
        CHECK(near(corner(ellipse(256, 64, 0, false), 0, 1), 92.7, .01));
        CHECK(near(corner(ellipse(96, 24, 0, true), 0, 1), 92.7, .001));
    }
    SECTION("LE11") {
        CHECK(near(le11(40, false), -105, .01));
        CHECK(near(le11(24, true), -105, .001));
    }
    SECTION("LE10") {
        for (bool quadratic : {false, true}) {
            auto m = quadratic ? ellipse(12, 8, 2, true) : ellipse(21, 14, 14, false);
            auto i = std::find(m.mesh.points.begin(), m.mesh.points.end(), Vec{2, 0, .6}) -
                     m.mesh.points.begin();
            auto v = corner(m, i, 1);
            CAPTURE(quadratic, v);
            CHECK(near(v, -5.38, quadratic ? .001 : .01));
        }
    }
}
namespace {
size_t point(const Mesh& mesh, double x, double y) {
    auto it = std::find(mesh.points.begin(), mesh.points.end(), Vec{x, y, 0});
    REQUIRE(it != mesh.points.end());
    return it - mesh.points.begin();
}
Stage rollers(const Mesh& mesh, double span, double y = 0) {
    Stage s;
    s.activation_c = 0;
    auto l = point(mesh, 0, y), r = point(mesh, span, y);
    s.fixed = {{l, 0, 0}, {l, 1, 0}, {r, 1, 0}};
    return s;
}
double mid(const Mesh& mesh, const State& s, double span, double y = 0) {
    return bow(s, point(mesh, 0, y), point(mesh, span / 2, y), point(mesh, span, y));
}
double cylinder(bool quadratic) {
    auto m = via(1, 2, 3, 1, 16, 2, 0, elastic(1000, 0), elastic(2000, 0), 0, 0);
    auto& s = m.stages[0];
    if (quadratic)
        elevate(m.mesh);
    s.fixed.clear();
    for (size_t i = 0; i < m.mesh.points.size(); i++) {
        auto [r, z, unused] = m.mesh.points[i];
        s.fixed.push_back({i, 1, 0});
        if (r == 1) {
            double weight = quadratic ? ((z == .25 || z == .75) ? 4. : 2.) / 12 : .5;
            s.loads.push_back({i, 0, 2 * pi * weight * ((z == 0 || z == 1) ? .5 : 1.)});
        }
    }
    // Lamé u=(Ar+B/r)/E. u_inner(2)=u_outer(2) fixes interface pressure.
    double pressure = (4. / 3) / (10. / 3 + 13. / 5);
    double expected = pressure * (4 + 9) / 5;
    auto state = solved(m);
    return state.displacement[point(m.mesh, 3, .5)][0] * 2000 / 3 / (expected * 8 / 13);
}
} // namespace
TEST_CASE("Lame compound cylinder and cyclic plated via", "[mechanics]") {
    auto a = cylinder(false), b = cylinder(true);
    CAPTURE(a, b);
    CHECK(near(a, 1, .01));
    CHECK(near(b, 1, .001));
    for (double bore : {0., .3}) {
        auto get = [&](int sectors) {
            auto m = via(bore, 1, 2, 2, 10, 12, sectors, elastic(110000, .3, 17e-6),
                         elastic(130000, .25, 3e-6), 150, 25);
            auto s = solved(m);
            CHECK_FALSE(ring(m, s, 0, 1, 0));
            auto v = ring(m, s, 1.1, 1.6, .4);
            REQUIRE(v);
            return *v;
        };
        auto ax = get(0), cyclic = get(64);
        CAPTURE(ax.radial_mpa, cyclic.radial_mpa, ax.hoop_mpa, cyclic.hoop_mpa, ax.protrusion_mm,
                cyclic.protrusion_mm);
        CHECK(near(ax.radial_mpa, cyclic.radial_mpa, .05));
        CHECK(near(ax.hoop_mpa, cyclic.hoop_mpa, .05));
        CHECK(near(ax.protrusion_mm, cyclic.protrusion_mm, .05));
    }
}
TEST_CASE("Bimetal curvature, simultaneous CLT and sequential build order", "[mechanics]") {
    auto m = single(stack(40, {{1, 0}, {1, 1}}, 80, 2), elastic(10000, 0));
    m.materials.push_back(elastic(10000, 0, 1e-5));
    elevate(m.mesh);
    auto& s = m.stages.front();
    s = rollers(m.mesh, 40);
    s.temperature_c = 100;
    auto state = solved(m);
    // Equal E, thickness and zero nu. Integrating free strain times z
    // through the section and dividing by I gives k=3 delta/(2 h).
    double k = 8 * mid(m.mesh, state, 40, 1) / (40 * 40);
    CAPTURE(k);
    CHECK(near(k, .00075, .001));
    s.activation_c.reset();
    CHECK_FALSE(solve(m).unassessed.empty());
    auto build = [](bool flip) {
        auto model = single(stack(20, {{.5, 1, flip ? 1u : 2u}, {1, 0}, {.5, 1, flip ? 2u : 1u}}, 40, 2),
                            elastic(20000, .25, 4e-6));
        model.materials.push_back(elastic(5000, .3, 25e-6));
        elevate(model.mesh);
        auto bc = rollers(model.mesh, 20, 1);
        bc.activation_c = 150;
        bc.temperature_c = 150;
        model.stages = {bc, bc, bc};
        model.stages[1].temperature_c = 80;
        model.stages[2].activation_c = 80;
        model.stages[2].temperature_c = 20;
        return mid(model.mesh, solved(model), 20, 1);
    };
    double first = build(false), second = build(true);
    CHECK(first * second < 0);
    CHECK(near(first, -second, .01));
    CHECK(die_underfill(8, 4, {1, 0}, {.1, 1}, {.3, 2}, 8, 1).cells.size() == 32);
    CHECK(bump(8, 4, {1, 0}, {.1, 1}, {.3, 2}, 8, 1).cells.size() == 40);
}
TEST_CASE("Constitutive reduction, exact supports, Maxwell hold and release", "[mechanics]") {
    auto m = single(stack(2, {{1, 0}}, 4, 2));
    auto& s = m.stages.front();
    s = rollers(m.mesh, 2);
    s.loads = {{point(m.mesh, 1, 1), 1, -10}};
    m.materials[0].stiffness = orthotropic({1000, 1500, 3000}, {.12, .13, .14}, {400, 500, 600});
    m.materials[0].stiffness[0][3] = m.materials[0].stiffness[3][0] = 5;
    auto state = solved(m);
    double force = 0;
    for (auto bc : s.fixed)
        if (bc.axis == 1)
            force += state.reaction[bc.node][1];
    CHECK(near(force, 10, 1e-9));
    auto& a = m.materials[0];
    a = elastic(1200, .2, 1e-5);
    a.tg_c = 20;
    a.above.fill(2e-5);
    a.prony = {{.3, 2}, {.2, 8}};
    a.shift = Wlf{2, 10, 20};
    m.mesh.mode = Mode::plane_strain;
    s.loads.clear();
    s.fixed.clear();
    s.temperature_c = 30;
    for (size_t i = 0; i < m.mesh.points.size(); i++) {
        s.fixed.push_back({i, 0, m.mesh.points[i][1] * .01});
        s.fixed.push_back({i, 1, 0});
    }
    Stage hold = s;
    hold.hold_s = .2;
    m.stages.push_back(hold);
    auto r = solve(m);
    REQUIRE(r.history.size() == 2);
    auto& q = r.history.back().samples.front();
    CHECK(near(q.stress[3], 5 * (.5 + .3 * std::exp(-1.) + .2 * std::exp(-.25)), .001));
    CHECK(near(q.stress[0], -.8, 1e-9));
    m.stages.push_back(rollers(m.mesh, 2));
    m.stages.back().temperature_c = 30;
    CHECK(std::abs(solved(m).samples.front().stress[3]) < 1e-8);
    m.materials[0].prony[0].fraction = 1;
    CHECK_FALSE(solve(m).unassessed.empty());
    CHECK_FALSE(solve({}).unassessed.empty());
}
namespace {
Moisture slab(double ratio) {
    Moisture m;
    m.mesh = stack(2, {{1, 0}}, 80, 1);
    for (auto& e : m.mesh.cells)
        if (m.mesh.points[e.nodes[0]][0] >= 1)
            e.material = 1;
    m.materials = {{{{85, 1}, {125, 2}}, 1, .001}, {{{85, 1}, {125, 2}}, ratio, .002}};
    m.schedule = {
        {85, .5, 200, {{{point(m.mesh, 0, 0), point(m.mesh, 0, 1)}, Exposure::saturation, .85}}}};
    m.bdf2 = true;
    return m;
}
// Equal diffusivities and unit layer widths. With one prescribed and one
// sealed face, continuity of w and flux gives tan²(lambda)=C1/C2.
double composite_mass(double ratio) {
    double theta = std::atan(1 / std::sqrt(ratio)), mass = 1 + ratio;
    for (int n = -12; n <= 12; n++) {
        double k = theta + n * pi;
        mass -= std::exp(-.5 * k * k) / (k * k);
    }
    return .85 * mass;
}
} // namespace
TEST_CASE("Crank slab and two-layer uptake, sealed mass and Robin bake", "[moisture]") {
    for (double ratio : {1., 10.}) {
        auto m = slab(ratio);
        m.schedule.push_back(
            {85, .1, 5, {{{point(m.mesh, 0, 0), point(m.mesh, 0, 1)}, Exposure::sealed}}});
        m.schedule.push_back(
            {125, 1., 20, {{{point(m.mesh, 0, 0), point(m.mesh, 0, 1)}, Exposure::transfer, 0, 10}}});
        auto result = diffuse(m);
        INFO(result.unassessed);
        REQUIRE(result.history.size() == 225);
        auto& soak = result.history[199];
        CAPTURE(soak.mass, composite_mass(ratio));
        CHECK(near(soak.mass, composite_mass(ratio), .005));
        CHECK(near(result.history[204].mass, soak.mass, .001));
        CHECK(result.history.back().mass < soak.mass);
        for (auto& u : result.history) {
            CHECK(near(u.exchange, u.mass, .002));
            CHECK(std::all_of(u.wetness.begin(), u.wetness.end(),
                              [](double v) { return v >= 0 && v <= 1 + 1e-9; }));
        }
        size_t node = point(m.mesh, 1, 0), i = 0;
        for (auto& e : m.mesh.cells)
            for (auto x : e.nodes) {
                if (x == node)
                    CHECK(soak.concentration[i] == soak.wetness[node] * (e.material ? ratio : 1.));
                i++;
            }
    }
}
TEST_CASE("Signed hygrothermal bow, mesh refinement and missing inputs", "[moisture]") {
    auto warped = [](int n, bool flip) {
        Moisture m = slab(1);
        m.mesh = stack(10, {{1, size_t(flip)}, {1, size_t(!flip)}}, 10 * n, n);
        m.initial.assign(m.mesh.points.size(), .85);
        m.schedule = {{100, .01, 1, {}}};
        auto bc = rollers(m.mesh, 10, 1);
        auto r = hygrothermal(m, {elastic(10000, .2), elastic(10000, .2)}, bc);
        REQUIRE(r.unassessed.empty());
        return mid(m.mesh, r.history[0], 10, 1);
    };
    double v = warped(4, false), w = warped(8, false);
    CHECK(near(v, w, .05));
    CHECK(near(w, -warped(8, true), .01));
    auto m = slab(1);
    m.materials[0].beta.reset();
    CHECK_FALSE(hygrothermal(m, {}, {}).unassessed.empty());
    m = slab(1);
    m.materials[0].saturation.reset();
    CHECK_FALSE(diffuse(m).unassessed.empty());
    m = slab(1);
    m.materials[0].diffusivity.clear();
    CHECK_FALSE(diffuse(m).unassessed.empty());
}
TEST_CASE("Axisymmetric and solid sealed diffusion with thermal transfer", "[moisture]") {
    for (int sectors : {0, 16}) {
        auto m = slab(1);
        m.mesh = via(.5, 1, 2, 2, 2, 2, sectors, elastic(), elastic(), 0, 0).mesh;
        m.initial.assign(m.mesh.points.size(), 1);
        m.schedule = {{85,
                       1,
                       2,
                       {{sectors ? std::vector<size_t>{0, 1, 7} : std::vector<size_t>{0, 1},
                         Exposure::transfer, 0, 50}}}};
        auto r = diffuse(m);
        INFO(r.unassessed);
        REQUIRE(r.history.size() == 2);
        CHECK(r.history[1].mass < r.history[0].mass);
    }
}
TEST_CASE("Uniaxial elastomer, symmetric wall squeeze and release", "[gasket]") {
    Gasket g;
    g.wall = {1., 0., true};
    g.width = 2;
    g.thickness = 1;
    g.depth = 3;
    g.travel = {0, .1, .2, 0, -.1};
    for (double c2 : {0., .1}) {
        g.rubber = {.5, c2, 2000, {{0, 0}}, .03};
        for (double d : {.1, .2}) {
            double l = 1 - d;
            g.rubber.curve.push_back({d, (1 + 2 * c2 / l) * (1 / (l * l) - l)});
        }
        auto r = squeeze(g);
        INFO(r.unassessed);
        REQUIRE(r.path.size() == 5);
        CHECK(r.path[0].force_n == 0);
        CHECK(r.path[3].force_n == 0);
        CHECK(r.path[4].lid_gap == .1);
        for (int i : {1, 2})
            CHECK(near(r.path[i].nominal_pressure, g.rubber.curve[i][1], .03));
    }
    g.wall = {.05, .01, true};
    for (bool axis : {false, true}) {
        CAPTURE(axis);
        if (axis)
            g.inner_radius = 5;
        auto r = squeeze(g);
        INFO(r.unassessed);
        REQUIRE(r.path.size() == 5);
        CHECK(r.path[2].penetration < .005 * g.thickness);
        CHECK(r.path[2].wall_gap < 1e-9);
        CHECK(r.path[2].force_n > 0);
    }
    g.rubber.curve.clear();
    CHECK_FALSE(squeeze(g).unassessed.empty());
    g.wall.tolerance_mm.reset();
    CHECK_FALSE(squeeze(g).unassessed.empty());
}
TEST_CASE("Kirsch finite-distance stress and pin bearing", "[gasket]") {
    Mount p;
    p.hole_radius = 1;
    p.reinforced_radius = 2;
    p.outer_radius = 24;
    p.thickness = 1;
    p.laminate = p.reinforcement = {{0, 0}, {.02, 400}};
    p.pin = {0, 0, true};
    p.offset = .005;
    p.poisson = .3;
    p.remote_mpa = 1;
    auto r = bearing(p);
    INFO(r.unassessed);
    CAPTURE(r.concentration);
    REQUIRE(r.unassessed.empty());
    CHECK(near(r.concentration, 3, .05));
    p.remote_mpa.reset();
    p.bearing_mm = .001;
    p.offset = .1;
    p.angular = 16;
    p.radial = 6;
    p.reinforcement.back()[1] = 600;
    auto b = bearing(p);
    INFO(b.unassessed);
    REQUIRE(b.unassessed.empty());
    CHECK(b.force_n > 0);
    CHECK(b.strain < 0);
    p.bearing_mm.reset();
    p.preload_n = b.force_n;
    auto f = bearing(p);
    INFO(f.unassessed);
    REQUIRE(f.unassessed.empty());
    CHECK(near(f.travel_mm, .001, 1e-5));
    p.laminate.clear();
    CHECK_FALSE(bearing(p).unassessed.empty());
}

TEST_CASE("Simultaneous glass build-up matches laminate force and moment balance", "[mechanics]") {
    // Scalar CLT limit of item 671 with nu=0. Integrate A,B,D about the
    // bottom face of an asymmetric, three-ply laminate including the bond.
    std::vector<Layer> layers{{1, 0}, {.125, 1}, {.375, 2}};
    auto m = single(stack(40, layers, 80, 2), elastic(70000, 0, 4e-6));
    m.materials.push_back(elastic(5000, 0, 25e-6));
    m.materials.push_back(elastic(110000, 0, 17e-6));
    elevate(m.mesh);
    auto bc = rollers(m.mesh, 40);
    bc.activation_c = 150;
    bc.temperature_c = 25;
    m.stages = {bc};
    double a = 0, b = 0, d = 0, n = 0, moment = 0, z = 0;
    for (auto layer : layers) {
        auto& law = m.materials[layer.material];
        double t = layer.thickness, midpoint = z + t / 2, ea = law.stiffness[0][0] * t;
        double thermal = ea * law.alpha[0] * (bc.temperature_c - *bc.activation_c);
        a += ea;
        b += ea * midpoint;
        d += ea * (midpoint * midpoint + t * t / 12);
        n += thermal;
        moment += thermal * midpoint;
        z += t;
    }
    double clt = (a * moment - b * n) / (a * d - b * b);
    auto s = solved(m);
    double k = 8 * mid(m.mesh, s, 40) / (40 * 40);
    CAPTURE(clt, k);
    CHECK(near(k, clt, .01));
}
TEST_CASE("Refuse inconsistent stage data, malformed meshes and boundary declarations", "[mechanics]") {
    auto m = single(stack(2, {{1, 0}}, 2, 1));
    m.stages[0] = rollers(m.mesh, 2);
    m.stages[0].fixed.push_back({0, 0, .1});
    CHECK_FALSE(solve(m).unassessed.empty());
    m.stages[0].fixed.clear();
    CHECK_FALSE(solve(m).unassessed.empty());
    m.stages[0] = rollers(m.mesh, 2);
    m.stages[0].nodal_c = {1};
    CHECK_FALSE(solve(m).unassessed.empty());
    m.stages[0].nodal_c.clear();
    m.mesh.cells.back().nodes[0] = m.mesh.points.size();
    CHECK_FALSE(solve(m).unassessed.empty());
    auto w = slab(1);
    w.schedule[0].surfaces.push_back(w.schedule[0].surfaces.front());
    CHECK_FALSE(diffuse(w).unassessed.empty());
    w = slab(1);
    w.schedule[0].surfaces[0].ambient = 1.1;
    CHECK_FALSE(diffuse(w).unassessed.empty());
    w = slab(1);
    w.initial.assign(w.mesh.points.size(), 1);
    w.schedule = {
        {125, 1000, 2, {{{point(w.mesh, 0, 0), point(w.mesh, 0, 1)}, Exposure::saturation, 0}}}};
    auto dry = diffuse(w);
    REQUIRE(dry.history.size() == 2);
    CHECK(dry.history.back().mass >= 0);
}
TEST_CASE("Four concurrent screens reproduce serial fields exactly", "[determinism]") {
    auto run = [] {
        auto m =
            via(0, 1, 2, 1, 4, 4, 32, elastic(100000, .25, 17e-6), elastic(70000, .22, 4e-6), 150, 25);
        auto result = solve(m);
        std::vector<double> values;
        auto& s = result.history.at(0);
        auto append = [&](auto v) { values.insert(values.end(), v.begin(), v.end()); };
        for (auto v : s.displacement)
            append(v);
        for (auto v : s.reaction)
            append(v);
        for (auto& q : s.samples) {
            append(q.stress);
            append(q.strain);
        }
        Moisture w;
        w.mesh = m.mesh;
        w.materials = {{{{85, 1}}, 1, .1}, {{{85, 2}}, 10, .2}};
        w.initial.assign(w.mesh.points.size(), 0);
        w.initial[0] = 1;
        w.schedule = {{85, 1, 4, {}}};
        auto history = diffuse(w).history;
        for (auto& u : history) {
            append(u.wetness);
            append(u.concentration);
            values.push_back(u.mass);
        }
        Gasket g;
        g.rubber = {.5, 0, 2000, {{0, 0}, {.2, .7625}}, .03};
        g.wall = {.05, 0., true};
        g.thickness = 1;
        g.width = 2;
        g.depth = 1;
        g.travel = {.1};
        values.push_back(squeeze(g).path.at(0).force_n);
        return values;
    };
    auto serial = run();
    std::array<std::future<std::vector<double>>, 4> concurrent;
    for (auto& job : concurrent)
        job = std::async(std::launch::async, run);
    for (auto& job : concurrent) {
        auto v = job.get();
        REQUIRE(v.size() == serial.size());
        CHECK(std::equal(v.begin(), v.end(), serial.begin()));
    }
}
