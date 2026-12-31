// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <future>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <stdexcept>

#include "kr/em3d_cma.hpp"
#include "kr/em3d_electrothermal.hpp"
#include "kr/em3d_floquet_array.hpp"

namespace {
using namespace kr;
using Complex = std::complex<double>;
constexpr double light = 299792458, pi = std::numbers::pi;

PecSurface plate(bool slot = false, int nx = 8, int ny = 4) {
    PecSurface s;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i)
            s.vertices_m.push_back({.1 * i / nx, .04 * j / ny, 0});
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            if (slot && i == nx / 2 && j > 0 && j < ny - 1) continue;
            std::size_t a = j * (nx + 1) + i, b = a + nx + 1;
            s.triangles.push_back({a, a + 1, b + 1});
            s.triangles.push_back({a, b + 1, b});
        }
    return s;
}

PecSurface sphere(int levels) {
    PecSurface s;
    s.vertices_m = {{1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (std::size_t i = 0; i < 4; ++i) {
        s.triangles.push_back({i, (i + 1) % 4, 4});
        s.triangles.push_back({(i + 1) % 4, i, 5});
    }
    while (levels-- > 0) {
        auto old = s.triangles;
        s.triangles.clear();
        std::map<std::pair<std::size_t, std::size_t>, std::size_t> ids;
        auto mid = [&](std::size_t a, std::size_t b) {
            auto [it, added] = ids.emplace(std::minmax(a, b), s.vertices_m.size());
            if (added) {
                CmaPoint p{};
                for (int j = 0; j < 3; ++j)
                    p[j] = s.vertices_m[a][j] + s.vertices_m[b][j];
                double r = std::hypot(p[0], p[1], p[2]);
                for (double& x : p)
                    x /= r;
                s.vertices_m.push_back(p);
            }
            return it->second;
        };
        for (auto [a, b, c] : old) {
            auto u = mid(a, b), v = mid(b, c), w = mid(c, a);
            s.triangles.insert(s.triangles.end(), {{a, u, w}, {u, b, v}, {w, v, c}, {u, v, w}});
        }
    }
    // Equal-volume faceted sphere, radius 1 m.
    double volume = 0;
    for (auto t : s.triangles) {
        auto a = s.vertices_m[t[0]], b = s.vertices_m[t[1]], c = s.vertices_m[t[2]];
        for (int j = 0; j < 3; ++j)
            volume += a[j] * (b[(j + 1) % 3] * c[(j + 2) % 3] - b[(j + 2) % 3] * c[(j + 1) % 3]) / 6;
    }
    for (auto& p : s.vertices_m)
        for (auto& x : p)
            x *= std::cbrt(4 * pi / (3 * volume));
    return s;
}

double mie(double ka) {
    // Riccati-Bessel functions and derivatives for both PEC polarizations.
    Complex prev(std::sin(ka), -std::cos(ka));
    Complex h = prev / ka - Complex(std::cos(ka), std::sin(ka));
    double total = 0;
    for (int n = 1; n <= 12; ++n) {
        Complex dh = prev - h * (n / ka);
        total += (2 * n + 1) * (std::norm(h.real() / h) + std::norm(dh.real() / dh));
        auto next = h * ((2 * n + 1) / ka) - prev;
        prev = h;
        h = next;
    }
    return 2 * pi * total / (ka * ka);
}

TEST_CASE("CMA checks the radiation pencil before whitening") {
    auto m = characteristic_modes({2, 1, 1, 2}, {3, 0, 0, 3}, 2, 0);
    CHECK(std::abs(m.modes[0].lambda - 1) < 1e-12);
    CHECK(std::abs(m.modes[1].lambda - 3) < 1e-12);
    CHECK(m.diagonal_loading == 0);
    auto repeated = characteristic_modes({1, 0, 0, 1}, {1, 0, 0, 1}, 1);
    CHECK(repeated.modes.front().ambiguous);
    CHECK_THROWS(characteristic_modes({1e-200}, {1e200}, 1));
    CHECK(characteristic_modes({1, 1, 1, 1}, {1, 0, 0, 1}, 1).diagonal_loading > 0);
    CHECK_THROWS_AS(characteristic_modes({1, 1, 1, 1}, {1, 0, 0, 1}, 1, 0), std::invalid_argument);
    CHECK_THROWS(characteristic_modes({1, 2, 2, 1}, {1, 0, 0, 1}, 1));
    CHECK_THROWS(characteristic_modes({1, 0, 1, 1}, {1, 0, 0, 1}, 1));
    CHECK_THROWS(characteristic_modes({1}, {1}, 0));
}

TEST_CASE("100 by 40 mm PEC sheet follows the same current through a significance crossing") {
    auto mesh = plate();
    std::vector<double> frequencies;
    for (int i = 5; i <= 30; ++i)
        frequencies.push_back(i * 1e8);
    auto sweep = sweep_cma(mesh, frequencies, 4);
    REQUIRE(sweep.size() == 26);
    for (auto& s : sweep) {
        for (auto& m : s.modes) {
            CHECK(m.correlation > .98);
            CHECK_FALSE(m.ambiguous);
            CHECK(m.significance > 0);
            CHECK(m.significance <= 1);
            CHECK(m.centroid_current_a_m.size() == mesh.triangles.size());
        }
    }
    CHECK(sweep.back().modes[3].significance > sweep.back().modes[0].significance);
    auto resonance = [](const PecSurface& p) {
        auto bracket = sweep_cma(p, {1.31e9, 1.34e9}, 1);
        double a = bracket[0].modes[0].lambda, b = bracket[1].modes[0].lambda;
        REQUIRE(a < 0);
        REQUIRE(b > 0);
        return 1.31e9 + 3e7 * a / (a - b);
    };
    double f = resonance(mesh);
    CHECK(std::abs(f / resonance(plate(false, 12, 6)) - 1) < .01);
    // The free-space half-wave estimate ignores the finite width and end fields.
    // Preserve the discrepancy, do not rescale the impedance to force a match.
    CHECK(f < light / (2 * .1));
    auto peak = sweep_cma(mesh, {f}, 1).front().modes.front();
    CHECK(peak.significance > .99999);
    CHECK(std::abs(peak.angle_deg - 180) < .1);
    auto slotted = sweep_cma(plate(true), {f}, 1).front();
    auto& mode = slotted.modes.front();
    CHECK(std::abs(mode.lambda) > .05);
    auto feeds = mode.feed_mwc;
    REQUIRE(feeds.size() == slotted.edges.size());
    auto strongest = std::max_element(feeds.begin(), feeds.end(),
                                      [](auto a, auto b) { return std::abs(a) < std::abs(b); });
    CHECK(std::abs(*strongest) > 5 * std::abs(feeds.front()));
    auto [a, b] = slotted.edges[strongest - feeds.begin()];
    auto p = mesh.vertices_m[a], q = mesh.vertices_m[b];
    CHECK(std::abs((p[0] + q[0]) / 2 - .05) < .03);
    mesh.finite_dielectric_stack = true;
    CHECK_THROWS_AS(sweep_cma(mesh, {f}, 1), std::invalid_argument);
}

TEST_CASE("Driven RWG extinction agrees with PEC Mie scattering at two electrical radii") {
    auto s = sphere(2);
    for (double ka : {1., 2.}) {
        double hz = ka * light / (2 * pi);
        CHECK(std::abs(pec_scattering_m2(s, hz) / mie(ka) - 1) < .02);
    }
    CHECK_THROWS(pec_scattering_m2(s, 1e9, {1, 0, 0}));
    s.triangles.push_back(s.triangles[0]);
    CHECK_THROWS(pec_scattering_m2(s, 1e9));
}

using Pol = FloquetPolarization;
FloquetCell cell(double pitch, double offset = 0) {
    FloquetCell c;
    c.pitch_x_m = pitch;
    c.pitch_y_m = std::sqrt(pitch * pitch - offset * offset);
    c.offset_x_m = offset;
    c.top_attribute = 5;
    c.bottom_attribute = 6;
    c.orders = {{0, 0, Pol::TE}, {-1, 0, Pol::TM}, {1, 0, Pol::RHCP}, {0, 1, Pol::LHCP}};
    FloquetPoint a = {pitch, 0, 0}, b = {offset, c.pitch_y_m, 0};
    for (int i = 0; i < 2; ++i) {
        auto& [d, r] = c.sides[i];
        auto u = i ? a : b, v = i ? b : a;
        d.attribute = 2 * i + 1;
        d.vertices_m = {{0, 0, 0}, u, {u[0], u[1], .01}, {0, 0, .01}};
        d.triangles = {{0, 1, 2}, {0, 2, 3}};
        r = d;
        ++r.attribute;
        for (auto& p : r.vertices_m)
            for (int j = 0; j < 3; ++j)
                p[j] += v[j];
        r.triangles = {{3, 2, 0}, {2, 1, 0}};
    }
    return c;
}

TEST_CASE("Oblique slab transmission matches the Fresnel multiple-reflection series") {
    double er = 4.3, h = .003;
    auto c = cell(.005, .0025);
    c.reference_spacing_m = h;
    std::vector<FloquetScan> scans;
    for (int i = 0; i <= 60; i += 5)
        scans.push_back({10e9, double(i), 20});
    for (auto pol : {Pol::TE, Pol::TM}) {
        c.orders[0].polarization = pol;
        auto results = sweep_floquet(c, scans, [&](auto& req) {
            CHECK(req.palace_json.find("\"Periodic\"") != std::string::npos);
            CHECK(req.palace_json.find("\"FloquetPort\"") != std::string::npos);
            CHECK(req.palace_json.find("RHCP") != std::string::npos);
            CHECK(req.palace_json.find("LHCP") != std::string::npos);
            CHECK(req.channels[1].kz.imag() < 0);
            std::vector<FloquetS> waves(4, {NAN, NAN});
            waves.front() = floquet_slab(req.scan, pol, er, h);
            return waves;
        });
        for (auto& r : results) {
            auto s = r.scan;
            double theta = s.theta_deg * pi / 180, k = 2 * pi * s.frequency_hz / light;
            double n = std::sqrt(er), ct = std::cos(theta),
                   ct2 = std::cos(std::asin(std::sin(theta) / n));
            double rho =
                pol == Pol::TE ? (ct - n * ct2) / (ct + n * ct2) : (ct2 - n * ct) / (ct2 + n * ct);
            auto p = std::polar(1., -k * n * ct2 * h);
            auto t = (1 - rho * rho) * p / (1. - rho * rho * p * p);
            CHECK(std::abs(r.s21 / t - 1.) < .005);
            CHECK(std::abs(r.gamma_active - rho * (1. - p * p) / (1. - rho * rho * p * p)) < .005);
            REQUIRE(r.ipd_deg);
            CHECK(std::abs(*r.ipd_deg + std::arg(t * std::polar(1., k * ct * h)) * 180 / pi) < 1e-9);
            CHECK(std::abs(r.outgoing_power - 1) < 1e-12);
            CHECK_FALSE(r.grating_lobe);
        }
    }
}

TEST_CASE("Thick high Dk grounded patch lattice encounters the TM surface wave") {
    // Single spatial harmonic patch aperture model. The grounded slab input
    // admittance cancels air admittance at the TM pole. A finite patch weights
    // the pole by its aperture transform. This is a reduced-order fixture.
    double f = 10e9, k = 2 * pi * f / light, er = 10.2, period = .5 * light / f;
    auto c = cell(period);
    c.orders[0].polarization = Pol::TM;
    c.substrate_dk = er;
    double beta = 1.5 * k, q = std::sqrt(er * k * k - beta * beta);
    c.substrate_height_m = std::atan(er * std::sqrt(beta * beta - k * k) / q) / q;
    auto sweep = sweep_floquet(c, {{f, 0, 0}, {f, 30, 0}, {f, 60, 0}}, [&](auto& req) {
        double b = std::abs(req.channels[1].kx);
        double normal = std::sqrt(er * k * k - b * b);
        double susceptance =
            k / std::sqrt(b * b - k * k) - er * k / (normal * std::tan(normal * c.substrate_height_m));
        double u = b * .004 / 2;
        auto z = 1. + .1 * std::pow(std::sin(u) / u, 2) / Complex(.0001, susceptance);
        std::vector<FloquetS> waves(4);
        waves[0].reflection = (z - 1.) / (z + 1.);
        return waves;
    });
    CHECK_FALSE(sweep[0].scan_blind);
    CHECK(sweep[1].scan_blind);
    CHECK_FALSE(sweep[2].scan_blind);
    CHECK_FALSE(sweep[1].ipd_deg);
    CHECK(std::abs(sweep[1].gamma_active) > .99);
}

TEST_CASE("Periodic boundaries fail closed and propagating orders count toward passivity") {
    auto c = cell(.05);
    auto run = [&](double t) {
        return sweep_floquet(c, {{1e10, 10, 0}}, [&](auto&) {
            std::vector<FloquetS> waves(4);
            waves[0].reflection = .8;
            waves[1].transmission = t;
            return waves;
        });
    };
    CHECK(run(.5).front().grating_lobe);
    c.orders.resize(1);
    auto fundamental =
        sweep_floquet(c, {{1e10, 0, 0}}, [](auto&) { return std::vector<FloquetS>{{.1, .9}}; });
    CHECK(fundamental.front().grating_lobe);
    c = cell(.05);
    c.orders.back() = {0, 0, Pol::LHCP};
    CHECK_THROWS(run(.1));
    c = cell(.05);
    CHECK_THROWS(run(.7));
    CHECK_THROWS(run(NAN));
    c.sides[0].receiver.triangles = {{0, 1, 3}, {1, 2, 3}};
    CHECK_THROWS(run(0));
    c = cell(.05);
    c.sides[1].receiver.vertices_m[0][2] += .00001;
    CHECK_THROWS(run(0));
    c = cell(.05);
    c.sides[0].receiver.triangles.pop_back();
    CHECK_THROWS(run(0));
}

// Simultaneous normalized impedance solve V=ZI, V=a+b, I=a-b.
// Nearest-neighbour mutual reactance and matched self impedance.
std::vector<Complex> simultaneous(const std::vector<Complex>& a) {
    std::vector<Complex> b(16);
    for (int iter = 0; iter < 50; ++iter) {
        auto old = b;
        for (int i = 0; i < 16; ++i) {
            Complex sum{};
            for (int j = 0; j < 16; ++j)
                if (std::abs(i / 4 - j / 4) + std::abs(i % 4 - j % 4) == 1) sum += a[j] - old[j];
            b[i] = Complex(0, .09) * sum;
        }
    }
    return b;
}

TEST_CASE("Coupled 4x4 embedded patterns reproduce a simultaneous multiport excitation") {
    FiniteArray a;
    a.rows = a.columns = 4;
    a.scattering.resize(256);
    for (int i = 0; i < 16; ++i) {
        a.positions_m.push_back({.015 * (i % 4), .015 * (i / 4), 0});
        a.taper.push_back(i % 4 == 0 || i % 4 == 3 ? .6 : 1);
    }
    auto field = [&](int angle, auto& incident, auto& reflected) {
        Complex sum{};
        for (int i = 0; i < 16; ++i)
            sum +=
                (incident[i] - reflected[i]) *
                std::polar(1., 2 * pi * 1e10 / light * a.positions_m[i][0] * std::sin(angle * pi / 180));
        return sum;
    };
    for (int angle = -80; angle <= 80; ++angle) {
        a.embedded.emplace_back();
        a.sidelobe_region.push_back(std::abs(angle - 24) > 34);
    }
    for (int j = 0; j < 16; ++j) {
        std::vector<Complex> unit(16);
        unit[j] = 1;
        auto b = simultaneous(unit);
        for (int i = 0; i < 16; ++i)
            a.scattering[i * 16 + j] = b[i];
        for (int angle = -80; angle <= 80; ++angle)
            a.embedded[angle + 80].push_back(field(angle, unit, b));
    }
    FloquetScan scan{1e10, 24, 0};
    auto r = synthesize_active_array(a, scan);
    std::vector<Complex> expected;
    for (int i = 0; i < 16; ++i)
        expected.push_back(
            std::polar(a.taper[i], -2 * pi * 1e10 / light * .015 * (i % 4) * std::sin(24 * pi / 180)));
    auto b = simultaneous(expected);
    for (int i = 0; i < 16; ++i) {
        REQUIRE(r.active_s[i]);
        CHECK(std::abs(*r.active_s[i] - b[i] / expected[i]) < .005);
        CHECK(*r.vswr[i] >= 1);
    }
    for (int angle = -80; angle <= 80; ++angle)
        CHECK(std::abs(20 * std::log10(std::abs(r.field[angle + 80] / field(angle, expected, b)))) < .05);
    a.phase_bits = 2;
    auto quantized = synthesize_active_array(a, scan);
    REQUIRE(quantized.sidelobe_db);
    REQUIRE(r.sidelobe_db);
    CHECK(std::abs(*quantized.sidelobe_db - *r.sidelobe_db) > .1);
    a.taper[5] = 0;
    auto broken = synthesize_active_array(a, scan);
    CHECK_FALSE(broken.active_s[5]);
    CHECK_FALSE(broken.vswr[5]);
    CHECK(std::abs(broken.field[104] - quantized.field[104]) > .1);
    a.scattering.assign(256, 0);
    CHECK_THROWS(synthesize_active_array(a, scan));
    a.rows = 9;
    CHECK_THROWS(synthesize_active_array(a, scan));
}

RfHeatProblem line() {
    RfHeatProblem p;
    p.cells = {{{.1, 0, 0}, 5.8e7, 4, .01, .004, .002, 80e-6, 16e-6}};
    // Uniform resistive line with distributed cooling. Both heat terms
    // integrate to their physical power over the trace area / substrate volume.
    p.em = [](auto& cells, double power) {
        auto& c = cells.front();
        double conductor = power * .08 * 5.8e7 / c.sigma_s_m, dielectric = power * .02 * c.df / .01;
        return RfSolution{conductor + dielectric,
                          1e9 * .1 / c.position_m[0] * std::sqrt(4 / c.dk),
                          std::sqrt(1 - (conductor + dielectric) / power),
                          {{0, 1e-4, conductor / 1e-4}},
                          {{0, 2e-7, dielectric / 2e-7}}};
    };
    p.thermal = [](auto& watts) { return std::vector<double>{25 + 4 * watts[0]}; };
    return p;
}

TEST_CASE("Coupled uniform line heat balance, hot transmission, resonant shift and CW limit") {
    auto p = line();
    p.two_way = false;
    auto cold = solve_rf_heat(p, 100);
    CHECK(cold.status == RfHeatStatus::OneWay);
    CHECK(cold.iterations == 1);
    CHECK(std::abs(cold.max_temperature_c - 65) < 1e-9);
    REQUIRE(cold.delta_s21_magnitude);
    CHECK(std::abs(*cold.delta_s21_magnitude / (std::sqrt(1 - .1 * (1 + .0036 * 40)) - std::sqrt(.9)) -
                   1) < .02);
    p.two_way = true;
    p.ceiling_search_upper_w = 200;
    auto hot = solve_rf_heat(p, 100);
    REQUIRE(hot.status == RfHeatStatus::Converged);
    double rise = 40 / (1 - 40 * .0036);
    CHECK(std::abs((hot.max_temperature_c - 25) / rise - 1) < .02);
    REQUIRE(hot.delta_s21_magnitude);
    double delta = std::sqrt(1 - rise / 400) - std::sqrt(.9);
    CHECK(std::abs(*hot.delta_s21_magnitude / delta - 1) < .02);
    REQUIRE(hot.delta_f_hz);
    CHECK(std::abs(*hot.delta_f_hz / (-1e9 * (16e-6 + .5 * 80e-6) * rise) - 1) < .02);
    REQUIRE(hot.safe_cw_w);
    CHECK(std::abs(*hot.safe_cw_w / (75 / (.4 * (1 + 75 * .0036))) - 1) < .001);
    p.ceiling_search_upper_w = 100;
    CHECK_FALSE(solve_rf_heat(p, 100).safe_cw_w);
}

TEST_CASE("Spatial losses respect the two percent boundary and convergence contract") {
    auto p = line();
    p.cells.push_back(p.cells[0]);
    double factor = 1.02;
    p.em = [&](auto&, double) {
        return RfSolution{10, 1e9, .9, {{0, 1, 6 * factor}}, {{1, 1, 4 * factor}}};
    };
    p.thermal = [](auto& q) { return std::vector<double>{25 + q[0], 25 + 3 * q[1]}; };
    auto r = solve_rf_heat(p, 100);
    CHECK(std::abs(r.max_temperature_c - 37.24) < 1e-10);
    CHECK(std::abs(r.worst_power_error - .02) < 1e-12);
    factor = 1.021;
    CHECK_THROWS_AS(solve_rf_heat(p, 100), std::invalid_argument);
    factor = .979;
    CHECK_THROWS(solve_rf_heat(p, 100));
    p = line();
    p.max_iterations = 8;
    p.thermal = [](auto& q) { return std::vector<double>{q[0] > 11 ? 25. : 70.}; };
    auto oscillating = solve_rf_heat(p, 100);
    CHECK(oscillating.iterations == 8);
    CHECK(oscillating.status == RfHeatStatus::Unresolved);
    CHECK_FALSE(oscillating.delta_f_hz);
    for (bool cte : {true, false}) {
        p = line();
        (cte ? p.cells[0].cte_per_k : p.cells[0].tcdk_per_k).reset();
        auto missing = solve_rf_heat(p, 100);
        CHECK(missing.status == RfHeatStatus::Unassessed);
        CHECK_FALSE(missing.delta_f_hz);
        CHECK_FALSE(missing.delta_s21_magnitude);
        CHECK_FALSE(missing.safe_cw_w);
    }
    CHECK_THROWS(solve_rf_heat(p, -1));
    p.thermal = [](auto&) { return std::vector<double>{}; };
    CHECK_THROWS(solve_rf_heat(p, 100));
}
TEST_CASE("Dielectric cavity dimensions and permittivity shift together about a fixed anchor") {
    RfHeatProblem p;
    p.anchor_m = {.01, .02, 0};
    p.cells = {{{.04, .06, 0}, 0, 6, .001, 0, 0, 110e-6, 22e-6}};
    p.em = [](auto& cells, double power) {
        auto& cell = cells[0];
        double a = cell.position_m[0] - .01, b = cell.position_m[1] - .02;
        double f = light * .5 * std::hypot(1 / a, 1 / b) / std::sqrt(cell.dk);
        return RfSolution{power * .2, f, .8, {}, {{0, 1e-6, power * .2 / 1e-6}}};
    };
    p.thermal = [](auto& q) { return std::vector<double>{25 + 3 * q[0]}; };
    auto result = solve_rf_heat(p, 100);
    REQUIRE(result.delta_f_hz);
    double cold = light * .5 * std::hypot(1 / .03, 1 / .04) / std::sqrt(6.);
    CHECK(std::abs(*result.delta_f_hz / cold / (-77e-6 * 60) - 1) < .02);
    CHECK(std::abs(result.hot[0].position_m[0] - .04 - .03 * 22e-6 * 60) < 1e-12);

    // Constant heat alone must not declare convergence if RF is oscillating.
    p.max_iterations = 6;
    p.em = [high = false](auto&, double) mutable {
        high = !high;
        return RfSolution{10, high ? 1e9 : 1.1e9, .8, {}, {{0, 1, 10}}};
    };
    auto unsettled = solve_rf_heat(p, 100);
    CHECK(unsettled.status == RfHeatStatus::Unresolved);
    CHECK_FALSE(unsettled.delta_f_hz);
    p.em = [](auto& cells, double) {
        double density = cells[0].temperature_c > 25 ? 11 : 10;
        return RfSolution{10, 1e9, .8, {}, {{0, 1, density}}};
    };
    CHECK_THROWS(solve_rf_heat(p, 100));
}

TEST_CASE("Independent solves have identical results with one and four workers") {
    auto run = [](int i) {
        double f = 1e9 + i * 1e8;
        auto modes = sweep_cma(plate(false, 4, 2), {f, f + 1e8}, 2);
        auto heat = solve_rf_heat(line(), 50 + 5 * i);
        auto scan = sweep_floquet(cell(.01), {{f, 10. + i, 30}}, [](auto& req) {
            std::vector<FloquetS> data(req.channels.size());
            data[0] = floquet_slab(req.scan, Pol::TE, 4, .005);
            return data;
        });
        std::vector<double> values = {heat.max_temperature_c,    *heat.delta_f_hz,
                                      *heat.delta_s21_magnitude, scan.front().gamma_active.real(),
                                      scan.front().s21.imag(),   *scan.front().ipd_deg};
        for (auto& sample : modes)
            for (auto& m : sample.modes) {
                values.push_back(m.lambda);
                values.push_back(m.correlation);
                values.insert(values.end(), m.current.begin(), m.current.end());
            }
        return values;
    };
    std::vector<std::vector<double>> serial;
    for (int i = 0; i < 4; ++i)
        serial.push_back(run(i));
    std::vector<std::future<std::vector<double>>> workers;
    for (int i = 0; i < 4; ++i)
        workers.push_back(std::async(std::launch::async, run, i));
    for (int i = 0; i < 4; ++i)
        CHECK(workers[i].get() == serial[i]);
}
}  // namespace
