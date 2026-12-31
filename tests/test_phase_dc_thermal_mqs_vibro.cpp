// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/magnetics_mqs_fem.hpp"
#include "kr/thermal_transient_nl.hpp"
#include "kr/vibro_acoustic_piezo.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <thread>

namespace {
using namespace kr::thermal_nl;
constexpr double pi = std::numbers::pi;
bool near(double value, double expected, double tolerance) {
    return std::abs(value - expected) <= tolerance * std::abs(expected);
}
// Unit cross-section, length, conductivity and volumetric heat capacity.
Mesh bar(unsigned n) {
    Mesh m;
    m.thickness_m = 1;
    for (unsigned i = 0; i <= n; ++i) {
        for (int j = 0; j < 2; ++j)
            m.nodes.push_back({{double(i) / n, double(j), 0}, {}});
        unsigned a = 2 * i;
        if (i) {
            m.elements.push_back({{a - 2, a, a + 1}, 1, 0, 0, 1});
            m.elements.push_back({{a - 2, a + 1, a - 1}, 1, 0, 0, 1});
        }
    }
    return m;
}
Values end_load(size_t n, bool right = false) {
    Values w(n);
    w[right ? n - 2 : 0] = w[right ? n - 1 : 1] = .5;
    return w;
}
double end_mean(const Values& t) {
    return .5 * (t.back() + t[t.size() - 2]);
}

TEST_CASE("944 radiating rod (T2 geometry), Kirchhoff transform and steady plate (T4 geometry)") {
    auto m = bar(12);
    Values t(26, 300), w(26);
    double radiation = .8 * 5.670374419e-8 * (std::pow(400., 4) - std::pow(300., 4));
    for (unsigned j : {0u, 1u}) {
        m.nodes[j].fixed_k = 400 + radiation;
        m.films.push_back({24 + j, .5, 300, .8, 0});
    }
    auto s = steady(m, t, w);
    REQUIRE(s.state == State::Balanced);
    CHECK(s.relative_imbalance < .01);
    CHECK(near(end_mean(s.kelvin), 400, .001));
    auto f = transfer(m, t, w, {{"tip", end_load(26, true)}}, 0, .1, 1);
    REQUIRE(f.state == State::Balanced);
    CHECK(near(f.k_w[0][0].real(), 1 / (1 + 4 * .8 * 5.670374419e-8 * 400 * 400 * 400), .001));
    CHECK(transfer(m, t, w, {{"tip", end_load(26, true)}}, 0, 200, 100).state == State::Invalid);
    m.newton_limit = 1;
    CHECK(steady(m, t, w).state == State::Unresolved);
    CHECK(transfer(m, t, w, {{"tip", end_load(26, true)}}, 0, 1, 1).state == State::Unresolved);
    m.newton_limit = 32;
    m.films.clear();
    for (unsigned j : {0u, 1u}) {
        m.nodes[j].fixed_k = 300;
        m.nodes[24 + j].fixed_k = 400;
    }
    for (auto& e : m.elements) {
        e.slope_w_mk2 = .01;
        e.reference_k = 300;
    }
    s = steady(m, t, w);
    REQUIRE(s.state == State::Balanced);
    CHECK(near(.5 * (s.kelvin[12] + s.kelvin[13]) - 300, (std::sqrt(2.5) - 1) * 100, .001));
    for (auto& e : m.elements)
        e.slope_w_mk2 = 0;
    // Affine manufactured solution on a plate with mixed boundaries.
    for (unsigned i = 0; i < 26; ++i) {
        auto& x = m.nodes[i].xyz_m;
        if (m.nodes[i].fixed_k) m.nodes[i].fixed_k = 300 + 100 * x[0] + 10 * x[1];
        w[i] = (i % 2 ? 10. : -10.) / 12;
    }
    s = steady(m, t, w);
    REQUIRE(s.state == State::Balanced);
    CHECK(near(s.kelvin[13], 360, .001));
}

TEST_CASE("944 two-dimensional steady Fourier plate with interior nodes") {
    using namespace kr::thermal_nl;
    constexpr unsigned n = 20;
    Mesh m;
    m.thickness_m = 1;
    for (unsigned j = 0; j <= n; ++j)
        for (unsigned i = 0; i <= n; ++i) {
            Node node{{double(i) / n, double(j) / n, 0}, {}};
            if (!i || !j || i == n || j == n) node.fixed_k = 300 + (j == n ? 100 * std::sin(pi * i / n) : 0);
            m.nodes.push_back(node);
            if (i && j) {
                unsigned a = j * (n + 1) + i;
                m.elements.push_back({{a - n - 2, a - n - 1, a}, 1, 0, 0, 1});
                m.elements.push_back({{a - n - 2, a, a - 1}, 1, 0, 0, 1});
            }
        }
    auto r = steady(m, Values(m.nodes.size(), 300), Values(m.nodes.size()));
    REQUIRE(r.state == State::Balanced);
    CHECK(near(r.kelvin[m.nodes.size() / 2] - 300, 100 * std::sinh(pi / 2) / std::sinh(pi), .005));
}
TEST_CASE("944 transient bar (T3 geometry) and semi-infinite convective step") {
    auto m = bar(60);
    Values t(122, 300);
    auto a = end_load(122), b = end_load(122, true);
    for (unsigned j : {0u, 1u})
        m.nodes[j].fixed_k = 400;
    auto h = pulse(m, t, a, b, {.001, 1, 100, 100, 100});
    REQUIRE(h.state == State::Balanced);
    // Image solution at x=0.5, insulated right end.
    auto image = [](double x) { return std::erfc(x / (2 * std::sqrt(.1))); };
    auto& v = h.samples.back().kelvin;
    CHECK(near(.5 * (v[60] + v[61]) - 300, 100 * (image(.5) + image(1.5) - image(2.5)), .005));
    for (unsigned j : {0u, 1u}) {
        m.nodes[j].fixed_k.reset();
        m.films.push_back({j, .5, 400, 0, 2});
    }
    h = pulse(m, t, b, a, {.0005, .001, 80, 80, 80, Step::CrankNicolson});
    REQUIRE(h.state == State::Balanced);
    CHECK(near(h.z_k_w.back() * .001, 100 * (1 - std::exp(.16) * std::erfc(.4)), .005));
}
TEST_CASE("944 repeated pulse and spatial transfer versus diffusion and a lumped RC") {
    auto m = bar(1);
    Values a{2. / 6, 1. / 6, 1. / 6, 2. / 6}, t(4, 300);
    for (unsigned j = 0; j < 4; ++j)
        m.films.push_back({j, a[j], 300, 0, 1});
    for (auto method : {Step::CrankNicolson, Step::Bdf2}) {
        auto h = pulse(m, t, a, a, {.002, 3, 500, 1000, 1500, method});
        REQUIRE(h.state == State::Balanced);
        double e = std::exp(-1.);
        CHECK(near(h.z_k_w[499], 1 - e, .005));
        CHECK(near(h.z_k_w.back(), (1 - e) * (1 + e * e), .005));
        for (auto& s : h.samples)
            REQUIRE(s.relative_imbalance < .01);
    }
    m = bar(24);
    for (unsigned i : {0u, 1u})
        m.films.push_back({i, .5, 300, 0, 1});
    t.assign(50, 300);
    Values w(50);
    std::vector<Footprint> ports{{"left", end_load(50)}, {"right", end_load(50, true)}};
    auto f = transfer(m, t, w, ports, 1, .1, 1);
    REQUIRE(f.state == State::Balanced);
    auto q = std::sqrt(std::complex<double>(0, 2 * pi));
    auto exact = 1. / (std::cosh(q) + q * std::sinh(q));
    CHECK(near(std::abs(f.k_w[0][1]), std::abs(exact), .02));
    CHECK(std::abs(std::arg(f.k_w[0][1] / exact)) < pi / 90);
    CHECK(std::abs(f.k_w[0][1] - f.k_w[1][0]) < 1e-10);
    f = transfer(m, t, w, ports, 0, .1, 1);
    REQUIRE(f.state == State::Balanced);
    CHECK(near(f.k_w[1][1].real(), 2, .01));
    CHECK(transfer(m, t, w, ports, 0, 1, .1).state == State::Invalid);
    ports[0].name = "right";
    CHECK(transfer(m, t, w, ports, 0, 1, 1).state == State::Invalid);
}
TEST_CASE("944 axisymmetric cylinder, tetrahedron, bump sensitivity and invalid data") {
    auto m = bar(1);
    Values t(4, 300), w(4);
    CHECK(steady(m, t, w).state == State::Unresolved);
    m.geometry = Geometry::Axisymmetric;
    // Integral r Ni over the two unit triangles. Uniform heating must
    // raise each node by exactly one kelvin in a second at pi watts.
    Values uniform{1. / 4, 1. / 12, 1. / 4, 5. / 12};
    auto heating = pulse(m, t, uniform, uniform, {1, pi, 1, 1, 1});
    REQUIRE(heating.state == State::Balanced);
    for (double v : heating.samples[0].kelvin)
        CHECK(near(v - 300, 1, .0001));
    for (unsigned j : {0u, 2u})
        m.nodes[j].fixed_k = 300;
    w[1] = pi / 3;
    w[3] = 2 * pi / 3;
    auto s = steady(m, t, w);
    REQUIRE(s.state == State::Balanced);
    CHECK(near(s.kelvin[3] - 300, 1, .001));
    m.geometry = Geometry::Solid;
    m.elements = {{{0, 1, 2, 3}, 1, 0, 0, 1}};
    m.nodes[3].xyz_m = {0, 0, 1};
    m.nodes[1].fixed_k = 300;
    s = steady(m, t, w);
    REQUIRE(s.state == State::Balanced);
    CHECK(near(s.kelvin[3] - 300, 4 * pi, .001));
    m.films = {{0, 1, 300, 0, {}}};
    CHECK(steady(m, t, w).state == State::Invalid);
    m.films.clear();
    m.elements[0].capacity_j_m3k.reset();
    CHECK(steady(m, t, w).state == State::Invalid);
    CHECK(pulse(m, t, w, w, {}).state == State::Invalid);
    m = bar(1);
    m.elements[0].nodes[1] = 9;
    CHECK(steady(m, t, w).state == State::Invalid);
    m = bar(1);
    m.nodes[1] = m.nodes[0];
    CHECK(steady(m, t, w).state == State::Invalid);
    m = bar(1);
    m.newton_limit = 0;
    CHECK(pulse(m, t, end_load(4), end_load(4), {1, 1, 1, 1, 1}).state == State::Unresolved);
    CHECK(steady(m, {}, w).state == State::Invalid);
    Package p{2, 2, 2, {0, 1, 0, 1}, .001, 3e-7, .0002, .0005, 45, .4, 120, 1e5};
    auto r = extract(p, {1, 1});
    REQUIRE(r.state == State::Balanced);
    CHECK(near(r.resistance_k_w[0][0], r.resistance_k_w[1][1], .02));
    CHECK(near(r.resistance_k_w[0][1], r.resistance_k_w[1][0], .02));
    CHECK(r.open_delta_k[0][0] > r.open_delta_k[0][1]);
    CHECK(r.open_delta_k[1][1] > r.open_delta_k[1][0]);
    p.die[0] = 5;
    CHECK(extract(p, {1, 1}).state == State::Invalid);
    p.backside_h.reset();
    CHECK(extract(p, {1, 1}).state == State::Invalid);
}
} // namespace

namespace {
using namespace kr::mqs;
constexpr double mu0 = 4e-7 * pi;
using Z = std::complex<double>;
kr::mqs::Mesh grid(unsigned nx, unsigned ny, double h, bool axis = false) {
    kr::mqs::Mesh m;
    m.axisymmetric = axis;
    m.depth_m = 1;
    for (unsigned i = 0; i <= nx; ++i)
        m.x_m.push_back(h * i);
    for (unsigned i = 0; i <= ny; ++i)
        m.y_m.push_back(h * i);
    m.cells.resize(nx * ny);
    m.prescribed.resize((nx + 1) * (ny + 1));
    Material air;
    air.mu_r = 1;
    m.materials.push_back(air);
    return m;
}
TEST_CASE("945 hollow shell axial harmonic shielding and material limits") {
    constexpr unsigned n = 64;
    auto m = grid(n, 1, .001 / n, true);
    m.x_m.insert(m.x_m.begin() + 1, .005);
    for (unsigned i = 2; i <= n + 1; ++i)
        m.x_m[i] += .005;
    m.cells.resize(n + 1);
    m.prescribed.resize(2 * (n + 2));
    double b = m.x_m.back();
    for (unsigned i : {n + 1, 2 * n + 3})
        m.prescribed[i] = b * b / 2;
    Material metal = m.materials[0];
    metal.sigma_s_m = 5.8e7;
    metal.shield = true;
    m.materials.push_back(metal);
    for (unsigned i = 1; i <= n; ++i)
        m.cells[i].material = 1;
    m.sensors = {{0}};
    double hz = 2500;
    auto r = solve(m, hz);
    REQUIRE(r.status == Status::Solved);
    // Frobenius expansion about the bore of r psi'' - psi' = jw mu sigma r psi.
    double a = .005;
    Z k2(0, 2 * pi * hz * mu0 * metal.sigma_s_m);
    Z prev = 0, x = a * a / 2, y = a, psi = x + y * .001;
    for (int i = 0; i < 30; ++i) {
        Z next = (k2 * (a * x + prev) - double((i - 1) * (i + 1)) * y) / (a * (i + 2) * (i + 1));
        psi += next * std::pow(.001, i + 2);
        prev = x;
        x = y;
        y = next;
    }
    Z exact = .5 * b * b / psi;
    CHECK(std::abs(r.sensors[0].residual.y_t / exact - 1.) < .01);
    REQUIRE(r.sensors[0].attenuation_db);
    CHECK(near(*r.sensors[0].attenuation_db, -20 * std::log10(std::abs(exact)), .01));
    CHECK(solve(m, 1e9).status == Status::CoarseSkin);
    m.materials[1].mu_r = 100;
    CHECK(solve(m, 0).status == Status::Invalid);
    m.materials[1].linear_limit_t = .01;
    CHECK(solve(m, 0).status == Status::OutsideLinearRange);
    m.materials[1].linear_limit_t = 10;
    r = solve(m, 0);
    REQUIRE(r.status == Status::Solved);
    CHECK(near(r.sensors[0].residual.y_t.real(), b * b / (a * a + 100 * (b * b - a * a)), .001));
    m.materials[1].mu_r.reset();
    CHECK(solve(m, 0).status == Status::Invalid);
}
TEST_CASE("945 Dowell three-layer solid series winding, signed mutual and DC") {
    constexpr unsigned n = 32, layers = 3;
    auto m = grid(layers * n, 1, .001 / n);
    m.prescribed[layers * n] = m.prescribed.back() = 0;
    m.materials[0].sigma_s_m = 5.8e7;
    for (unsigned j = 0; j < layers; ++j) {
        m.windings.push_back({1, true, 1});
        for (unsigned i = 0; i < n; ++i)
            m.cells[j * n + i].winding = int(j);
    }
    double d = 1.5, hz = d * d / (pi * mu0 * 5.8e7 * 1e-6);
    auto r = solve(m, hz);
    REQUIRE(r.status == Status::Solved);
    double ac = 0, dc = 0, expected = 0;
    for (unsigned j = 0; j < layers; ++j) {
        dc += r.r_dc_ohm[j];
        for (unsigned k = 0; k < layers; ++k) {
            ac += r.impedance_ohm[j][k].real();
            CHECK(std::abs(r.impedance_ohm[j][k] - r.impedance_ohm[k][j]) < 1e-9);
        }
        expected += d / 2 *
                    ((std::sinh(d) + std::sin(d)) / (std::cosh(d) - std::cos(d)) +
                     std::pow(2 * j + 1, 2) * (std::sinh(d) - std::sin(d)) / (std::cosh(d) + std::cos(d)));
    }
    CHECK(near(ac / dc, expected / layers, .01));
    CHECK(r.proximity_ratio[0] > 1);
    r = solve(m, 0);
    REQUIRE(r.status == Status::Solved);
    CHECK(near(r.proximity_ratio[1], 1, 1e-10));
    CHECK(near(r.r_dc_ohm[0], 1 / (5.8e7 * .001 * m.y_m.back()), 1e-10));
    CHECK(near(r.inductance_h[0][0], mu0 * (2 + 1. / 3) * n, .001));
    m.windings[0].turns = 0;
    CHECK(solve(m, hz).status == Status::Invalid);
}
TEST_CASE("945 Helmholtz pair and Neumann coaxial mutual inductance") {
    kr::mqs::Mesh m = grid(50, 75, .04, true);
    for (double& y : m.y_m)
        y -= 1.5;
    // Grade the outer air domain while keeping square cells at both coils.
    for (double h = .05; m.x_m.back() < 12; h *= 1.22) {
        m.x_m.push_back(m.x_m.back() + h);
        m.y_m.push_back(m.y_m.back() + h);
        m.y_m.insert(m.y_m.begin(), m.y_m.front() - h);
    }
    auto nx = m.x_m.size(), ny = m.y_m.size();
    m.cells.resize((nx - 1) * (ny - 1));
    m.prescribed.resize(nx * ny);
    for (size_t i = 0; i < nx * ny; ++i)
        if (i < nx || i >= nx * (ny - 1) || i % nx == nx - 1) m.prescribed[i] = 0;
    Material copper = m.materials[0];
    copper.sigma_s_m = 5.8e7;
    m.materials.push_back(copper);
    m.windings = {{2, false, .5}, {2, false, .5}};
    for (size_t j = 0; j + 1 < ny; ++j) {
        double z = (m.y_m[j] + m.y_m[j + 1]) / 2;
        if (std::abs(std::abs(z) - .5) < .021)
            for (unsigned i : {24u, 25u})
                m.cells[j * (nx - 1) + i] = {1, z < 0 ? 0 : 1, 0};
        if (std::abs(z) < .01) m.sensors = {{unsigned(j * (nx - 1))}};
    }
    auto r = solve(m, 0);
    REQUIRE(r.status == Status::Solved);
    REQUIRE(r.sensors.size() == 1);
    CHECK(near(r.sensors[0].residual.y_t.real(), mu0 * std::pow(.8, 1.5), .01));
    double mutual = 0;
    for (int i = 0; i < 1024; ++i) {
        double c = std::cos(2 * pi * i / 1024);
        mutual += mu0 * pi * c / std::sqrt(3 - 2 * c) / 1024;
    }
    CHECK(near(r.inductance_h[0][1], 4 * mutual, .01));
    CHECK(near(r.inductance_h[0][1], r.inductance_h[1][0], 1e-10));
}
TEST_CASE("945 remanence, surrounding stress, virtual work, far limit and polarity") {
    auto m = grid(5, 2, .001, true);
    auto& mat = m.materials[0];
    mat.magnet = true;
    CHECK(solve(m, 0).status == Status::Invalid);
    mat.axial_remanence_t = 1.2;
    auto r = solve(m, 0);
    REQUIRE(r.status == Status::Solved);
    CHECK(near(r.field[0].y_t.real(), 1.2, .001));
    Disc a{.005, .002, 1.2, 1}, b = a;
    for (double gap : {.004, .12}) {
        auto f = retention(a, b, gap, .008, .002, {-.01});
        REQUIRE(f);
        CHECK(f->virtual_work_n < 0);
        CHECK(near(f->stress_n, f->virtual_work_n, .03));
        CHECK(f->sensor_bz_t[0] > 0);
        if (gap > .1) {
            double moment = pi * .005 * .005 * .002 * 1.2 / mu0;
            CHECK(near(f->stress_n, -3 * mu0 * moment * moment / (2 * pi * std::pow(gap + .002, 4)), .05));
        }
        b.remanence_t = -1.2;
        auto g = retention(a, b, gap, .008, .002, {});
        REQUIRE(g);
        CHECK(near(g->stress_n, -f->virtual_work_n, .03));
        b = a;
    }
    CHECK_FALSE(retention(a, b, .005, .004, .002, {}));
    CHECK_FALSE(retention(a, b, .005, .008, .005, {}));
    a.remanence_t.reset();
    CHECK_FALSE(retention(a, b, .005, .008, .002, {}));
    m.prescribed[0] = 1;
    CHECK(solve(m, 0).status == Status::Invalid);
    m.prescribed[0] = 0;
    m.sensors = {{99}};
    CHECK(solve(m, 0).status == Status::Invalid);
    m.x_m.clear();
    CHECK(solve(m, 0).status == Status::Invalid);
}
} // namespace

namespace {
using namespace kr::vibro;
Brick sample_pzt() {
    Brick b;
    b.lengths_m = {.0002, .0002, .001};
    b.cells = {1, 1, 32};
    b.restrained = {true, true, false};
    auto& m = b.material;
    m.density_kg_m3 = 7500;
    m.band_low_hz = 10;
    m.band_high_hz = 1e7;
    m.loss_factor = .002;
    for (int j = 0; j < 6; ++j)
        m.elastic_pa[j][j] = j < 3 ? 1e11 : 3e10;
    m.piezo_c_m2.emplace();
    (*m.piezo_c_m2)[2][2] = 15;
    for (int j = 0; j < 3; ++j)
        m.permittivity_f_m[j][j] = 1e-8;
    return b;
}
TEST_CASE("946 piezo thickness poles, terminal conditions, passive Y and reversed poling") {
    auto b = sample_pzt();
    auto m = assemble(b);
    REQUIRE(m);
    REQUIRE_FALSE(m->open_hz.empty());
    REQUIRE_FALSE(m->short_hz.empty());
    double cd = 1e11 + 225 / 1e-8, fp = std::sqrt(cd / 7500) / .002;
    double lo = 0, hi = pi / 2;
    for (int i = 0; i < 60; ++i) {
        double x = (lo + hi) / 2;
        if (x / std::tan(x) > 225 / 1e-8 / cd)
            lo = x;
        else
            hi = x;
    }
    CHECK(near(m->open_hz[0], fp, .005));
    CHECK(near(m->short_hz[0], fp * lo * 2 / pi, .005));
    CHECK(near(m->capacitance_f, 4e-13, .001));
    Drive d{1e6, Termination::Driven, 1, 0, 0};
    auto a = respond(*m, d);
    REQUIRE(a);
    CHECK(a->admittance_s.real() > 0);
    (*b.material.piezo_c_m2)[2][2] *= -1;
    auto reverse = assemble(b);
    REQUIRE(reverse);
    auto reversed = respond(*reverse, d);
    REQUIRE(reversed);
    CHECK(std::abs(reversed->extension_m / a->extension_m + 1.) < 1e-8);
    CHECK(std::abs(reversed->admittance_s / a->admittance_s - 1.) < 1e-8);
    d = {1e6, Termination::Short, 0, 0, 1};
    auto shorted = respond(*m, d);
    REQUIRE(shorted);
    CHECK(shorted->voltage_v == Complex{});
    d.termination = Termination::Open;
    auto open = respond(*m, d);
    REQUIRE(open);
    CHECK(std::abs(open->voltage_v) > 0);
    d.termination = Termination::Shunt;
    d.shunt_s = {0, 2 * pi * d.hz * m->capacitance_f};
    auto shunt = respond(*m, d);
    REQUIRE(shunt);
    CHECK(std::abs(shunt->voltage_v) < std::abs(open->voltage_v));
    CHECK(std::abs(shunt->voltage_v / open->voltage_v - a->admittance_s / (a->admittance_s + d.shunt_s)) <
          1e-7);
    d.shunt_s = -1;
    CHECK_FALSE(respond(*m, d));
    d.shunt_s = 0;
    d.hz = 2e7;
    CHECK_FALSE(respond(*m, d));
    b.layers = 4;
    b.fixed_base = true;
    b.mount_n_m = 100;
    auto stack = assemble(b);
    REQUIRE(stack);
    CHECK(near(stack->capacitance_f, 16 * m->capacitance_f, .001));
    b.material.piezo_c_m2.reset();
    CHECK_FALSE(assemble(b));
}
TEST_CASE("946 laterally restrained PZT cube overtones and PCB placement") {
    auto b = sample_pzt();
    b.lengths_m = {.001, .001, .001};
    b.cells = {2, 2, 20};
    auto cube = assemble(b);
    REQUIRE(cube);
    double fp = std::sqrt(1.225e11 / 7500) / .002;
    for (int i : {1, 2, 3})
        CHECK(std::any_of(cube->open_hz.begin(), cube->open_hz.end(),
                          [&](double f) { return near(f, i * fp, .01); }));
    b.cells = {2, 2, 3};
    b.restrained = {};
    b.mount_n_m = 1e5;
    b.fixed_base = true;
    REQUIRE(assemble(b));
    b.layers = 2;
    CHECK_FALSE(assemble(b));
    b.layers = 1;
    b.material.elastic_pa[1][1] = -1;
    CHECK_FALSE(assemble(b));
    std::vector<BendingMode> pcb{{1000, 2, 1}, {21000, 1, 1}, {10, 1, 1}};
    auto anti = audible(pcb, .25, .5, 1000, 10), node = audible(pcb, .49, .5, 1000, 10);
    REQUIRE(anti.size() == 1);
    REQUIRE(node.size() == 1);
    CHECK(20 * std::log10(std::abs(anti[0] / node[0])) > 10);
    CHECK(audible(pcb, -1, 1, 1, 1).empty());
}
Box cavity() {
    Box b;
    b.lengths_m = {.2, .2, .2};
    b.cells = {24, 24, 24};
    b.density_kg_m3 = 1.2;
    b.speed_m_s = 340;
    b.sealed.fill(true);
    return b;
}
TEST_CASE("946 rigid box eigenvalue multiplicity, blade tones, sealed surfaces and impedance") {
    auto b = cavity();
    auto f = modes(b, 1800);
    REQUIRE(f);
    REQUIRE(f->size() == 11);
    for (auto& mode : *f) {
        auto [l, m, n] = mode.index;
        if (mode.hz) CHECK(near(mode.hz, 850 * std::sqrt(l * l + m * m + n * n), .005));
    }
    CHECK(fan_overlap(*f, 10200, 5, 2, 6).size() == 6);
    b.cells[2] = 0;
    f = modes(b, 900);
    REQUIRE(f);
    CHECK(f->size() == 3);
    b.wall_m_pa_s[1] = 1 / (1.2 * 340);
    auto r = coupled(b, {.01, 200, 1, 1}, 450, 4000);
    REQUIRE(r);
    CHECK(near((r->pressure_pa / r->velocity_m_s).real(), 1.2 * 340, .02));
    CHECK(r->air_w > 0);
    CHECK(r->relative_power_error <= .01);
    b.wall_m_pa_s[1] = -1;
    CHECK_FALSE(modes(b, 1000));
    b.wall_m_pa_s[1] = 0;
    b.sealed[3] = false;
    CHECK_FALSE(modes(b, 1000));
    CHECK_FALSE(coupled(b, {1, 1, 1, 1}, 100, 200));
}
TEST_CASE("946 vent pressure transfer, perforation damping and Helmholtz resonance") {
    Duct d{.05, .0001, 48, 0, 0};
    double rho = 1.2, c = 340, z = rho * c / d.area_m2;
    auto r = duct(d, rho, c, 1000, z);
    REQUIRE(r);
    CHECK(std::abs(r->input_pa_s_m3 / z - 1.) < .02);
    CHECK(std::abs(r->pressure_ratio - std::exp(Complex(0, -2 * pi * 1000 * .05 / c))) < .02);
    double volume = .001;
    d.end_correction_m = .01;
    d.resistance_pa_s_m3 = 10000;
    double exact = c / (2 * pi) * std::sqrt(d.area_m2 / (volume * .06));
    double low = .9 * exact, high = 1.1 * exact;
    for (int i = 0; i < 25; ++i) {
        double f = (low + high) / 2;
        r = duct(d, rho, c, f, Complex(0, -rho * c * c / (2 * pi * f * volume)));
        REQUIRE(r);
        if (r->input_pa_s_m3.imag() < 0)
            low = f;
        else
            high = f;
    }
    CHECK(near(low, exact, .02));
    CHECK(near(r->input_pa_s_m3.real(), d.resistance_pa_s_m3, .001));
    d.cells = 1;
    CHECK_FALSE(duct(d, rho, c, 1000, z));
    d.resistance_pa_s_m3 = -1;
    CHECK_FALSE(duct(d, rho, c, 100, z));
}
TEST_CASE("946 piston-air spring and independent interface real power") {
    auto b = cavity();
    b.lengths_m = {.01, .1, .1};
    b.cells = {8, 8, 8};
    Piston p{.05, 1000, 1, 1};
    double f0 = std::sqrt((1000 + 1.2 * 340 * 340 * .01 / .01) / .05) / (2 * pi);
    double low = .9 * f0, high = 1.1 * f0;
    for (int i = 0; i < 24; ++i) {
        double f = (low + high) / 2;
        auto a = coupled(b, p, f, 2500);
        REQUIRE(a);
        if ((1. / a->velocity_m_s).imag() < 0)
            low = f;
        else
            high = f;
    }
    CHECK(near(low, f0, .03));
    b.wall_m_pa_s[1] = 1e-6;
    auto r = coupled(b, p, f0, 2500);
    REQUIRE(r);
    CHECK(r->air_w > 0);
    CHECK(near(r->air_w, .005 * (r->pressure_pa * std::conj(r->velocity_m_s)).real(), .01));
    CHECK(r->relative_power_error <= .01);
    b.cells = {8, 32, 32};
    p.bending = {1, 1};
    auto flex = coupled(b, p, 100, 1000);
    REQUIRE(flex);
    auto rigid = coupled(b, {.05, 1000, 1, 1}, 100, 1000);
    REQUIRE(rigid);
    CHECK(
        near(std::abs((flex->pressure_pa / flex->velocity_m_s) / (rigid->pressure_pa / rigid->velocity_m_s)),
             std::pow(2 / pi, 4), .01));
    CHECK(flex->air_w > 0);
    CHECK(flex->relative_power_error <= .01);
    p.bending[0] = 32;
    CHECK_FALSE(coupled(b, p, 100, 1000));
    b.wall_m_pa_s[0] = 1;
    CHECK_FALSE(coupled(b, p, f0, 2500));
}
} // namespace

TEST_CASE("946 complex end-wall pole against a plane-wave reflection coefficient") {
    auto b = cavity();
    b.cells = {60, 2, 0};
    b.lengths_m[1] = .01;
    b.wall_m_pa_s[1] = .08 / (1.2 * 340);
    auto f = kr::vibro::impedance_pole(b, {1, 0, 0}, 15000);
    REQUIRE(f);
    CHECK(near(f->real(), 850, .005));
    CHECK(near(f->imag(), 340 * std::atanh(.08) / (.4 * pi), .02));
    CHECK_FALSE(kr::vibro::impedance_pole(b, {0, 0, 0}, 15000));
    CHECK_FALSE(kr::vibro::impedance_pole(b, {1, 0, 0}, 100));
}

namespace {
struct Repeat {
    std::vector<Complex> transfer, field;
    std::vector<double> pulse, frequencies;
    Complex extension{}, pressure{};
    bool operator==(const Repeat&) const = default;
};
Repeat representative_solves() {
    auto m = bar(5);
    m.films.push_back({0, .5, 300, .5, 1});
    Values t(12, 300), w(12);
    auto left = end_load(12), right = end_load(12, true);
    auto a = transfer(m, t, w, {{"a", left}, {"b", right}}, 1, .1, 1);
    auto p = pulse(m, t, right, left, {.01, 1, 5, 10, 30});
    auto magnet = grid(10, 2, .0001, true);
    magnet.materials[0].sigma_s_m = 5.8e7;
    magnet.windings = {{3, true, 1}};
    for (unsigned i = 0; i < magnet.cells.size(); ++i)
        if (i % 10) magnet.cells[i].winding = 0;
    auto h = kr::mqs::solve(magnet, 100);
    auto b = sample_pzt();
    b.cells[2] = 6;
    auto v = assemble(b).value();
    auto y = respond(v, {1000, Termination::Driven, 1, 0, 0}).value();
    auto air = coupled(cavity(), {1, 100, 1, 1}, 100, 2000).value();
    return {a.k_w.at(0), h.potential, p.z_k_w, v.short_hz, y.extension_m, air.pressure_pa};
}
} // namespace
TEST_CASE("944-946 one-thread baseline equals four concurrent solves") {
    auto reference = representative_solves();
    REQUIRE(reference.field.size() == 33);
    REQUIRE(reference.pulse.size() == 30);
    REQUIRE_FALSE(reference.frequencies.empty());
    std::array<Repeat, 4> actual;
    std::array<std::thread, 4> threads;
    for (size_t i = 0; i < threads.size(); ++i)
        threads[i] = std::thread([&, i] { actual[i] = representative_solves(); });
    for (auto& thread : threads)
        thread.join();
    for (auto& r : actual)
        CHECK(r == reference);
}

TEST_CASE("945 remanent FEM coenergy derivative and air-surface stress against disc reference") {
    auto m = grid(36, 64, .00025, true);
    // Graded exterior air, 4 mm radius, 2 mm thick, 4 mm gap.
    for (double h = .0003; m.x_m.back() < .05; h *= 1.35) {
        m.x_m.push_back(m.x_m.back() + h);
        m.y_m.push_back(m.y_m.back() + h);
        m.y_m.insert(m.y_m.begin(), m.y_m.front() - h);
    }
    auto nx = unsigned(m.x_m.size()), ny = unsigned(m.y_m.size()), mid = (ny - 1) / 2;
    m.cells.resize((nx - 1) * (ny - 1));
    m.prescribed.resize(nx * ny);
    for (unsigned i = 0; i < nx * ny; ++i)
        if (i < nx || i >= nx * (ny - 1) || i % nx == nx - 1) m.prescribed[i] = 0;
    auto magnet = m.materials[0];
    magnet.magnet = true;
    magnet.axial_remanence_t = 1;
    m.materials.push_back(magnet);
    m.materials.push_back(magnet);
    for (unsigned j = 0; j < 8; ++j)
        for (unsigned i = 0; i < 16; ++i) {
            m.cells[(mid - 16 + j) * (nx - 1) + i].material = 1;
            m.cells[(mid + 8 + j) * (nx - 1) + i].material = 2;
        }
    m.sensors = {{mid * (nx - 1)}};
    auto f = kr::mqs::fem_retention(m, 24, mid, mid + 24);
    REQUIRE(f);
    Disc d{.004, .002, 1, 1};
    auto ref = kr::mqs::retention(d, d, .004, .006, .002, {.002});
    REQUIRE(ref);
    CHECK(near(f->stress_n, ref->stress_n, .03));
    CHECK(near(f->virtual_work_n, ref->virtual_work_n, .03));
    CHECK(near(f->sensor_bz_t[0], ref->sensor_bz_t[0], .02));
    CHECK_FALSE(kr::mqs::fem_retention(m, 12, mid, mid + 24));
    CHECK_FALSE(kr::mqs::fem_retention(m, 24, mid + 9, mid + 24));
    CHECK_FALSE(kr::mqs::fem_retention(m, 24, mid + 24, mid));
    m.materials[2].axial_remanence_t = -1;
    auto g = kr::mqs::fem_retention(m, 24, mid, mid + 24);
    REQUIRE(g);
    CHECK(near(g->stress_n, -ref->stress_n, .03));
}

TEST_CASE("944 sub-nanowatt power cannot pass without a balancing sink") {
    auto m = bar(1);
    m.films = {{0, 1, 300, 0, 1e-6}};
    Values w(4);
    w[0] = 1e-12;
    auto s = steady(m, Values(4, 300), w);
    REQUIRE(s.state == State::Balanced);
    CHECK(near(s.kelvin[0] - 300, 1e-6, .01));
    m.newton_limit = 0;
    CHECK(steady(m, Values(4, 300), w).state == State::Unresolved);
}

TEST_CASE("945 shield linearity guard includes corners between quadrature samples") {
    auto m = grid(1, 1, 1);
    m.prescribed = {0, 0, 0, 1};
    m.materials[0].linear_limit_t = 1.25;
    CHECK(solve(m, 0).status == Status::OutsideLinearRange);
    m.materials[0].linear_limit_t = 1.5;
    CHECK(solve(m, 0).status == Status::Solved);
    m.axisymmetric = true;
    m.materials[0].sigma_s_m = 1;
    m.windings = {{1, true, 1}};
    m.cells[0].winding = 0;
    CHECK(solve(m, 0).status == Status::Invalid);
}
