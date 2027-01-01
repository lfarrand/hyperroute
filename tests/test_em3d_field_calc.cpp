// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_field_calc.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using P = EmPoint;
using C = EmPhasor;
constexpr double pi = std::numbers::pi, eta = 376.730313668;
constexpr C j{0, 1};

void accuracy(const char* quantity, C value, double exact, double limit_percent) {
    double error = 100 * std::abs(value - exact) / std::abs(exact);
    INFO(quantity << " error (%) = " << std::setprecision(17) << error);
    CHECK(error < limit_percent);
}

constexpr EmDimensions watts{1, 2, -3, 0}, volts{1, 2, -3, -1}, amps{0, 0, 0, 1}, joules{1, 2, -2, 0};
double calc(const EmFieldRecord& r, std::string expr, EmDimensions d = {}) {
    return evaluate_em(r, {std::move(expr), d}).value[0].real();
}
EmFieldCell box(P size) {
    EmFieldCell c;
    c.geometry_m = {{}, size};
    c.calibrated = true;
    c.fields.resize(1);
    return c;
}
TEST_CASE("TEM flux, sheet loss, tetrahedron interpolation and replay", "[calc]") {
    EmFieldRecord r;
    r.hz = 2.4e9;
    auto c = box({2, 3, 1});
    c.surface_ohm = .1;
    c.fields[0].e = {C{0, 2}, 0, 0};
    c.fields[0].h = {0, 2. * j / eta, 0};
    r.cells.push_back(c);
    r.domains = {{{0, {{}, {1, 0, 0}, {1, 1, 0}}}, {0, {{}, {1, 1, 0}, {0, 1, 0}}}}};
    EmRecipe flux{"IntegrateSurface(0, 0.5 * re(cross(E, conj(H))))", watts};
    auto expected = 12 / eta;
    auto q = evaluate_em(r, flux);
    accuracy("Cartesian flux", q.value[0], expected, .1);
    auto json = em_recipe_json(flux);
    CHECK(evaluate_em(r, read_em_recipe(json)).value == q.value);
    CHECK(std::abs(calc(r, "IntegrateSurface(0, .5*Rs*mag(H)*mag(H))", watts) - 1.2 / (eta * eta)) < 1e-14);
    CHECK(calc(r, "phase(dot(E,E))") == pi);
    CHECK(calc(r, "im(dot(E,conj(E)) / dot(E,E))") == 0);
    CHECK(calc(r, "-1 + 2 - 3") == -2);
    auto cartesian = r;
    auto& nodal = cartesian.cells[0].fields;
    nodal.resize(8);
    for (unsigned i = 0; i < 8; ++i)
        nodal[i].j[0] = double(i);
    auto interpolated = evaluate_em(cartesian, {"J", {0, -2, 0, 1}}, 0, {.25, .5, .75});
    CHECK(interpolated.vector);
    CHECK(interpolated.value[0] == C{4.25});
    CHECK_THROWS_AS(evaluate_em(cartesian, {"J", {0, -2, 0, 1}}, 0, {.25, .5, 1.01}), std::invalid_argument);
    r.cells[0].geometry_m = {{}, {2, 0, 0}, {0, 3, 0}, {0, 0, 4}};
    r.cells[0].fields.resize(4);
    r.cells[0].fields[1].j = {2, 0, 0};
    r.domains = {{{0, {}}}};
    CHECK(std::abs(calc(r, "IntegrateVolume(0,mag(J))", {0, 1, 0, 1}) - 2) < 1e-12);
}
TEST_CASE("Coax TEM radial voltage and closed azimuthal current", "[calc]") {
    EmFieldRecord r;
    r.hz = 1e9;
    r.domains.resize(2);
    double a = .001, b = .003, z0 = eta * std::log(b / a) / (2 * pi);
    constexpr int count = 128;
    for (int i = 0; i < count; ++i) {
        double dr = (b - a) / count, rho = a + (i + .5) * dr;
        auto c = box({dr, dr, dr});
        for (auto& p : c.geometry_m) p[0] += a + i * dr;
        c.fields[0].e[0] = 1 / (rho * std::log(b / a));
        r.domains[0].push_back({r.cells.size(), {{}, {1, 0, 0}}});
        r.cells.push_back(c);
        double t = 2 * pi * i / count, u = 2 * pi * (i + 1) / count;
        auto m = box({2 * a, 2 * a, a});
        m.geometry_m = {{-a, -a, 0}, {a, a, a}};
        m.fields[0].h = {-std::sin((t + u) / 2) / (2 * pi * a * z0),
                         std::cos((t + u) / 2) / (2 * pi * a * z0), 0};
        r.domains[1].push_back({r.cells.size(),
                                {{.5 + .5 * std::cos(t), .5 + .5 * std::sin(t), 0},
                                 {.5 + .5 * std::cos(u), .5 + .5 * std::sin(u), 0}}});
        r.cells.push_back(m);
    }
    auto v = calc(r, "IntegrateLine(0,E)", volts), i = calc(r, "IntegrateLine(1,H)", amps);
    accuracy("Coax V", v, 1, .2);
    accuracy("Coax I", i, 1 / z0, .2);
    accuracy("Coax Z0", calc(r, "IntegrateLine(0,E)/IntegrateLine(1,H)", {1, 2, -3, -2}), z0, .2);
}
TEST_CASE("TE101 rectangular cavity energies and dielectric Q", "[calc]") {
    EmFieldRecord r;
    r.domains.resize(1);
    double eps = 8.8541878128e-12, mu = 4e-7 * pi, w = .03, h = .01, d = .02, kx = pi / w, kz = pi / d;
    double omega = std::hypot(kx, kz) / std::sqrt(eps * mu);
    r.hz = omega / (2 * pi);
    constexpr int n = 16;
    for (int ix = 0; ix < n; ++ix)
        for (int iz = 0; iz < n; ++iz) {
            double x = (ix + .5) * pi / n, zp = (iz + .5) * pi / n;
            auto c = box({w / n, h, d / n});
            for (auto& p : c.geometry_m) {
                p[0] += ix * w / n;
                p[2] += iz * d / n;
            }
            c.epsilon = eps;
            c.mu = mu;
            c.loss_tangent = .002;
            c.fields[0].e[1] = std::sin(x) * std::sin(zp);
            c.fields[0].h = {-j * kz * std::sin(x) * std::cos(zp) / (omega * mu), 0,
                             j * kx * std::cos(x) * std::sin(zp) / (omega * mu)};
            r.domains[0].push_back({r.cells.size(), {}});
            r.cells.push_back(c);
        }
    std::string e = "IntegrateVolume(0, .25*eps*mag(E)*mag(E))",
                m = "IntegrateVolume(0,.25*mu*mag(H)*mag(H))";
    std::string loss = "IntegrateVolume(0,.5*(sigma+omega*eps*tanD)*mag(E)*mag(E))";
    double we = calc(r, "IntegrateVolume(0,We)", joules);
    double wm = calc(r, "IntegrateVolume(0,Wm)", joules);
    // The two squared sine factors each have a mean of one half.
    double exact = eps * w * h * d / 16;
    accuracy("Cavity We", we, exact, .5);
    accuracy("Cavity Wm", wm, exact, .5);
    accuracy("Cavity balance", we, wm, .5);
    accuracy("Cavity Q", calc(r, "omega*IntegrateVolume(0,We+Wm)/IntegrateVolume(0,DielectricLoss)"),
             500, .5);
    CHECK(std::abs(calc(r, e, joules) / calc(r, m, joules) - 1) < .005);
    CHECK(std::abs(calc(r, "omega*(" + e + "+" + m + ")/" + loss) / 500 - 1) < .005);
}
TEST_CASE("Field calculator refuses invalid domains, syntax and dimensions", "[calc]") {
    EmFieldRecord r{1, {box({1, 1, 1}), box({1, 1, 1})}, {{{0, {}}, {1, {}}}}};
    for (auto expr :
         {"E+H", "E", "cross(1,H)", "E*H", "phase(H)", "1/0", "exec(1)", "open('/etc')", "2;system()",
          "$(id)", "E.__class__", "1e9999", "()", "dot(E)", "1 2", "IntegrateVolume(0,IntegrateVolume(0,1))",
          "IntegrateLine(0,E)", "IntegrateVolume(9,E)"})
        CHECK_THROWS_AS(calc(r, expr), std::invalid_argument);
    CHECK_THROWS_AS(calc(r, std::string(128, '-') + "1"), std::invalid_argument);
    CHECK_THROWS_AS(read_em_recipe(em_recipe_json({"1", {}}) + "{}"), std::invalid_argument);
    auto energy = [&]() { return calc(r, "IntegrateVolume(0,1)", {0, 3, 0, 0}); };
    CHECK(energy() == 2);
    r.cells[1].absorbing = true;
    CHECK_THROWS_AS(energy(), std::invalid_argument);
    r.cells[1].absorbing = false;
    r.cells[1].calibrated = false;
    CHECK_THROWS_AS(energy(), std::invalid_argument);
}

TEST_CASE("A TEM wave gives the signed flux through two tetrahedron faces", "[calc][em3d]") {
    EmFieldRecord r;
    r.hz = 2.4e9;
    // Split the 2 by 3 aperture along its diagonal. Both faces point to +Z.
    for (bool second : {false, true}) {
        EmFieldCell c;
        c.geometry_m = {{0, 0, 0}, second ? P{2, 3, 0} : P{2, 0, 0},
                        second ? P{0, 3, 0} : P{2, 3, 0}, {.7, .9, 2}};
        c.calibrated = true;
        c.fields.resize(4);
        for (auto& f : c.fields) {
            f.e[0] = 2. * j;
            f.h[1] = 2. * j / eta;
        }
        r.cells.push_back(c);
    }
    r.domains = {{{0, {{}, {1, 0, 0}, {0, 1, 0}}}, {1, {{}, {1, 0, 0}, {0, 1, 0}}}}};
    EmRecipe recipe{"IntegrateSurface(0,Poynting)", watts};
    auto flux = evaluate_em(r, read_em_recipe(em_recipe_json(recipe)));
    accuracy("Tetrahedral flux", flux.value[0], 12 / eta, .1);
    for (auto& piece : r.domains[0]) std::swap(piece.vertices[1], piece.vertices[2]);
    CHECK(evaluate_em(r, recipe).value[0] == -flux.value[0]);
}

TEST_CASE("Reject hostile recipes before field access or storage", "[calc][em3d]") {
    for (auto expr : {"E+H", "mag(E)+E", "1/H", "E*E", "cross(E,2)", "dot(E,H)+omega",
                      "IntegrateVolume(0,SurfaceLoss)", "normal", "IntegrateLine(0,normal)",
                      "IntegrateSurface(0,IntegrateLine(1,E))", "IntegrateLine(-1,E)", "E[0]",
                      "load(1)", "system(1)", "1;echo", "nan", "inf", "1e+", "1..0", "E\n", "H\\x"}) {
        CAPTURE(expr);
        CHECK_THROWS_AS(em_recipe_json({expr, {}}), std::invalid_argument);
    }
    CHECK_THROWS_AS(em_recipe_json({std::string("1\0+2", 4), {}}), std::invalid_argument);
    std::string chain = "1";
    for (int i = 0; i < 48; ++i) chain += "+1";
    CHECK_THROWS_AS(em_recipe_json({chain, {}}), std::invalid_argument);
    chain = "1";
    for (int i = 0; i < 8; ++i) chain = "(" + chain + "+" + chain + ")";
    CHECK_THROWS_AS(em_recipe_json({chain, {}}), std::invalid_argument);
    CHECK_THROWS_AS(em_recipe_json({std::string(4096, ' ') + "1", {}}), std::invalid_argument);
    CHECK_THROWS_AS(read_em_recipe(R"({"expression":"E+H","si":[1,1,-3,-1]})"), std::invalid_argument);
    CHECK_THROWS_AS(read_em_recipe(R"({"expression":"1","si":[0,0,0,999999999999]})"), std::invalid_argument);
}

TEST_CASE("Check every piece and every point before use", "[calc][em3d]") {
    EmFieldRecord r{1, {box({1, 1, 1}), box({1, 1, 1})}, {}};
    for (auto vertices : {std::vector<P>{{}, {1, 0, 0}}, std::vector<P>{{}, {1, 0, 0}, {0, 1, 0}},
                          std::vector<P>{}})
        r.domains.push_back({{0, vertices}, {1, vertices}});
    EmRecipe line{"IntegrateLine(0,E)", volts}, surface{"IntegrateSurface(1,Poynting)", watts};
    EmRecipe volume{"IntegrateVolume(2,1)", {0, 3, 0, 0}};
    auto& cell = r.cells[1];
    cell.fields[0].e = {C{3, 4}, 0, 0};
    CHECK(evaluate_em(r, line).value[0] == C(3, 4));
    CHECK(calc(r, "real(IntegrateLine(0,E))", volts) == 3);
    CHECK(calc(r, "imag(IntegrateLine(0,E))", volts) == 4);
    CHECK(std::abs(calc(r, "phase(IntegrateLine(0,E))") - std::atan2(4., 3.)) < 1e-14);
    CHECK_THROWS_AS(evaluate_em(r, {"IntegrateLine(1,E)", volts}), std::invalid_argument);
    CHECK_THROWS_AS(evaluate_em(r, {"IntegrateSurface(2,Poynting)", watts}), std::invalid_argument);
    CHECK_THROWS_AS(evaluate_em(r, {"IntegrateVolume(0,1)", volume.expected}), std::invalid_argument);
    CHECK_THROWS_AS(evaluate_em(r, {"IntegrateLine(0,E)", amps}), std::invalid_argument);
    for (bool absorbing : {false, true}) {
        cell.absorbing = absorbing;
        cell.calibrated = absorbing;
        for (const auto& recipe : {line, surface, volume})
            CHECK_THROWS_AS(evaluate_em(r, recipe), std::invalid_argument);
        CHECK_THROWS_AS(evaluate_em(r, {"E", {1, 1, -3, -1}}, 1), std::invalid_argument);
        CHECK_THROWS_AS(evaluate_em(r, {"1", {}}, 1), std::invalid_argument);
        CHECK(calc(r, "mag(H)", {0, -1, 0, 1}) == 0);
    }
    cell.absorbing = false;
    cell.fields[0].e[0] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(evaluate_em(r, line), std::invalid_argument);
}
}  // namespace
