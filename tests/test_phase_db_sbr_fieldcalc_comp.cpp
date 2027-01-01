// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_blackbox_comp.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using P = EmPoint;
using C = EmPhasor;
constexpr double pi = std::numbers::pi, eta = 376.730313668, light = 299792458;
constexpr C j{0, 1};
constexpr P z{0, 0, 1};
void quad(EmSbrScene& s, P a, P b, P c, P d, std::size_t mat = 0) {
    s.mesh.push_back({a, b, c, mat});
    s.mesh.push_back({a, c, d, mat});
}
EmSbrScene aperture(double hz, double width) {
    EmSbrScene s;
    s.hz = hz;
    s.incident_w = width * width / (2 * eta);
    s.source.push_back({{0, 0, 0}, {width, 0, 0}, {0, width, 0}, z, {0, -1 / eta, 0}, {1, 0, 0}});
    s.look = {z};
    s.surfaces.emplace_back();
    s.density = 24;
    return s;
}
double norm2(EmComplex3 e) {
    return std::norm(e[0]) + std::norm(e[1]) + std::norm(e[2]);
}
TEST_CASE("Oblique air-dielectric-air slab has the Airy amplitude and phase", "[sbr]") {
    double hz = 24e9, lambda = light / hz, w = 3 * lambda, k = 2 * pi / lambda;
    auto s = aperture(hz, w);
    double tilt = pi / 6, dk = 3.2, h = .003;
    s.surfaces[0].stack = {{dk, 0, h / 2}, {dk, 0, h / 2}};
    double a = .07, b = .07 * std::tan(tilt);
    quad(s, {-a, -a, .08 - b}, {a, -a, .08 + b}, {a, a, .08 + b}, {-a, a, .08 - b});
    for (bool tm : {false, true}) {
        if (tm) {
            s.source[0].j = {-1 / eta, 0, 0};
            s.source[0].m = {0, -1, 0};
        }
        auto r = solve_em3d_sbr(s);
        double q = std::sqrt(dk - .25), c = std::cos(tilt);
        double rho = tm ? (q - dk * c) / (q + dk * c) : (c - q) / (c + q);
        C expected = (1 - rho * rho) * std::exp(-j * k * h * (q - c)) /
                     (1. - rho * rho * std::exp(-2. * j * k * q * h));
        C measured = r.field[0][tm ? 0 : 1] / (j * w * w / lambda);
        CHECK(std::abs(20 * std::log10(std::abs(measured / expected))) < .1);
        CHECK(std::abs(std::arg(measured / expected)) * 180 / pi < 1);
        CHECK(r.status == FdtdGain::valid);
    }
}
TEST_CASE("PEC dihedral and trihedral return the projected illuminated aperture", "[sbr]") {
    for (bool tri : {false, true}) {
        double hz = 60e9, w = .02, t = std::sqrt(.5), q = 1 / std::sqrt(3.), v = 1 / std::sqrt(6.);
        auto s = aperture(hz, w);
        P d = tri ? P{-q, -q, -q} : P{-t, -t, 0};
        P u{t, -t, 0}, b = tri ? P{-v, -v, 2 * v} : P{0, 0, 1};
        auto& tile = s.source[0];
        tile.centre_m = {.06, .060013, .060037};
        tile.direction = d;
        for (int i = 0; i < 3; ++i) {
            tile.u_m[i] = u[i] * w;
            tile.v_m[i] = b[i] * w;
            tile.j[i] = -u[i] / eta;
            tile.m[i] = -b[i];
            s.look[0][i] = -d[i];
        }
        // d cross u = b for the trihedral, also +Z for the dihedral.
        double h = .15;
        quad(s, {}, {0, h, 0}, {0, h, h}, {0, 0, h});
        quad(s, {}, {h, 0, 0}, {h, 0, h}, {0, 0, h});
        if (tri) quad(s, {}, {h, 0, 0}, {h, h, 0}, {0, h, 0});
        auto r = solve_em3d_sbr(s);
        CHECK(r.hits == 2 * s.density * s.density * (tri ? 3 : 2));
        CHECK(std::abs(r.gain_dbi[0] - 10 * std::log10(4 * pi * w * w * hz * hz / (light * light))) < .5);
        s.bounces = 1;
        CHECK(solve_em3d_sbr(s).status == FdtdGain::unresolved);
    }
}
TEST_CASE("77 GHz patch, curved 100 mm cover and conducting bezel", "[sbr]") {
    auto s = aperture(77e9, .012);
    s.surfaces[0].stack = {{2.6, .005, .0012}};
    s.surfaces.push_back({5.8e7, {}});
    auto height = [](double x) { return .05 - 4 * x * x; };
    for (int i = 0; i < 40; ++i) {
        double x = (i - 20) * .0025, y = (i - 19) * .0025;
        quad(s, {x, -.05, height(x)}, {y, -.05, height(y)}, {y, .05, height(y)}, {x, .05, height(x)});
    }
    for (double side : {-1., 1.}) {
        double a = .00541 * side, b = .05 * side;
        quad(s, {a, -.05, .025}, {b, -.05, .025}, {b, .05, .025}, {a, .05, .025}, 1);
        quad(s, {-.00541, a, .025}, {.00541, a, .025}, {.00541, b, .025}, {-.00541, b, .025}, 1);
    }
    for (double angle : {-.25, -.1, .1, .25})
        s.look.push_back({std::sin(angle), 0, std::cos(angle)});
    // The rim cuts through launch cells at both resolutions.
    s.density = 128;
    s.separation_m = .9;
    auto r = solve_em3d_sbr(s);
    CHECK(r.shift_db > 0);
    CHECK(r.shift_db <= .2);
    CHECK(r.hits == 2 * s.density * s.density);
    CHECK(r.status == FdtdGain::valid);
    CHECK(r.shadow_ripple_db > 0);
    auto bare = s;
    bare.mesh.resize(80);
    CHECK(solve_em3d_sbr(bare).gain_dbi[0] > r.gain_dbi[0]);
    REQUIRE(r.abs_s21);
    CHECK(*r.abs_s21 > 0);
    s.threads = 4;
    auto other = solve_em3d_sbr(s);
    CHECK(r.field == other.field);
    CHECK(r.gain_dbi == other.gain_dbi);
    CHECK(r.shift_db == other.shift_db);
    CHECK(r.abs_s21 == other.abs_s21);
}
TEST_CASE("Finite conductor reflection, free-space coupling and lossless transmission", "[sbr]") {
    double hz = 60e9, w = .02;
    auto s = aperture(hz, w);
    s.separation_m = .5;
    auto direct = solve_em3d_sbr(s);
    REQUIRE(direct.abs_s21);
    CHECK(std::abs(*direct.abs_s21 - w / (2 * std::sqrt(pi) * s.separation_m)) < 1e-13);
    quad(s, {-.03, -.03, .03}, {.03, -.03, .03}, {.03, .03, .03}, {-.03, .03, .03});
    s.surfaces[0].stack = {{1, 0, .003}};
    CHECK(std::abs(solve_em3d_sbr(s).boresight_loss_db) < 1e-10);
    s.look[0] = {0, 0, -1};
    s.surfaces[0] = {5.8e7, {}};
    auto reflected = solve_em3d_sbr(s);
    auto eps = C(1, -5.8e7 * eta * light / (2 * pi * hz));
    auto rho = (1. - std::sqrt(eps)) / (1. + std::sqrt(eps));
    auto phase = std::exp(-j * (4 * pi * hz / light) * .03);
    CHECK(std::abs(reflected.field[0][1] / direct.field[0][1] - rho * phase) < 1e-10);
}
TEST_CASE("A clipped PEC rim contributes fringe terms, poor sampling is unresolved", "[sbr]") {
    auto s = aperture(24e9, .04);
    s.density = 1;
    s.look.push_back({0, 0, -1});
    quad(s, {.003, -.05, .04}, {.06, -.05, .04}, {.06, .05, .04}, {.003, .05, .04});
    auto r = solve_em3d_sbr(s);
    CHECK(r.edge_terms > 0);
    CHECK(r.shift_db > .5);
    CHECK(r.status == FdtdGain::unresolved);
    auto rotated = s;
    for (auto& f : rotated.mesh) {
        for (auto p : {&f.a, &f.b, &f.c})
            std::swap((*p)[0], (*p)[1]);
    }
    CHECK(solve_em3d_sbr(rotated).shift_db > .5);
    s.mesh.push_back({{0, 0, .01}, {.001, 0, .01}, {0, .001, .01}});
    CHECK_THROWS_AS(solve_em3d_sbr(s), std::invalid_argument);
    s.mesh.pop_back();
    s.mesh[0].a[0] = 1.1;
    CHECK_THROWS_AS(solve_em3d_sbr(s), std::invalid_argument);
    s.mesh[0].a[0] = .7;
    s.hz = 120e9;
    CHECK_THROWS_AS(solve_em3d_sbr(s), std::invalid_argument);
}
EmComponent module(bool sma) {
    EmComponent c;
    c.high_m = {.04, .04, .005};
    c.divisions = {2, 2, 1};
    c.ports.push_back({{.01, .01, 0}, {.01, .02, 0}, -3, 50});
    if (sma) c.ports.push_back({{.01, .01, .005}, {.01, .02, .005}, 3, 50});
    c.samples = em_component_snp(sma ? "# GHz S RI R 50\n2.4 0 .1 .9 0 .9 0 0 .1 ! internal_via"
                                     : "! SECRET_NET\n# GHz S MA R 50\n2.4 .1 -90 ! buried_trace",
                                 c.ports);
    c.currents.resize(16 * c.ports.size());
    for (std::size_t i = 12; i < 16; ++i) {
        c.currents[i].j[1] = -1 / eta;
        c.currents[i].m[0] = 1;
        if (sma) {
            c.currents[i + 16].j[1] = -j / eta;
            c.currents[i + 16].m[0] = j;
        }
    }
    return c;
}
TEST_CASE("Patch and SMA export only public planes, S and closed currents", "[component]") {
    for (bool sma : {false, true}) {
        auto c = module(sma);
        auto bytes = export_hremcomp(c);
        for (auto secret :
             {"internal_via", "SECRET_NET", "buried_trace", "F.Cu", "In1.Cu", "stackup", "dielectric"})
            CHECK(bytes.find(secret) == std::string::npos);
        auto decoded = import_hremcomp(bytes);
        CHECK(export_hremcomp(decoded) == bytes);
        CHECK(decoded.ports[0].signal_m == c.ports[0].signal_m);
        for (std::size_t i = 0; i < c.ports.size(); ++i)
            for (std::size_t k = 0; k < c.ports.size(); ++k)
                CHECK(std::abs(decoded.samples[0].s[i][k] - c.samples[0].s[i][k]) <= 1e-12);
        for (auto host : {EmHost::sbr, EmHost::palace, EmHost::fdtd}) {
            auto m = mount_hremcomp(bytes, host, {.2, .1, .1}, 0, sma ? 1 : 0);
            CHECK(m.disclosure.find("re-scattering") != std::string::npos);
            CHECK(m.component.ports[0].signal_m[0] == .2 + .01);
            REQUIRE(m.source.size() == 16);
            auto s = aperture(2.4e9, .04);
            s.source = m.source;
            s.density = 4;
            s.look.push_back({.6, 0, .8});
            auto result = solve_em3d_sbr(s);
            double reference = .04 * .04 * 2.4e9 / light;
            double x = pi * .04 * .6 * 2.4e9 / light;
            double off_axis = reference * .9 * std::sin(x) / x;
            CHECK(std::abs(10 * std::log10(norm2(result.field[1]) / (off_axis * off_axis))) < .1);
            CHECK(std::abs(10 * std::log10(norm2(result.field[0]) / (reference * reference))) < .1);
            CHECK(std::abs(result.field[0][1] - j * reference *
                                                    std::exp(j * (2 * pi * 2.4e9 / light) * (.1 + .005)) *
                                                    (sma ? j : C{1})) < 1e-12);
        }
    }
}
TEST_CASE("Archive fails closed on edits, invalid boxes and coherent active modes", "[component]") {
    auto c = module(true);
    auto bytes = export_hremcomp(c);
    for (auto pos : {std::size_t(0), bytes.find('\n') + 2, bytes.size() - 4}) {
        auto bad = bytes;
        bad[pos] ^= 1;
        CHECK_THROWS_AS(import_hremcomp(bad), std::invalid_argument);
    }
    CHECK_THROWS_AS(import_hremcomp(bytes + "x"), std::invalid_argument);
    CHECK_THROWS_AS(import_hremcomp(""), std::invalid_argument);
    c.currents.pop_back();
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
    c = module(true);
    c.ports[0].signal_m[2] = .001;
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
    c = module(true);
    for (auto& row : c.samples[0].s)
        for (auto& x : row)
            x = .6;
    CHECK_THROWS_AS(export_hremcomp(c), std::invalid_argument);
    CHECK_THROWS_AS(em_component_snp("# Hz S RI R 50\n1 .6 0 .6 0 .6 0 .6 0", c.ports),
                    std::invalid_argument);
    // Replace all four entries with 0.6 and hash the edited table. Even
    // with a matching digest the receive matrix has a singular value 1.2.
    auto start = bytes.find('\n') + 1;
    for (int i = 0; i < 8; ++i) {
        auto bits = std::bit_cast<std::uint64_t>(i % 2 ? 0. : .6);
        for (int b = 0; b < 8; ++b)
            bytes[start + (23 + i) * 8 + b] = char(bits >> (8 * b));
    }
    auto manifest = bytes.rfind("{\"sha256\":\"");
    REQUIRE(manifest != bytes.npos);
    const std::string prefix = "{\"sha256\":\"";
    bytes.resize(manifest);
    bytes += prefix + input_sha256(bytes) + "\"}\n";
    CHECK_THROWS_AS(import_hremcomp(bytes), std::invalid_argument);
    auto ports = module(false).ports;
    CHECK_THROWS_AS(em_component_snp("# Hz S RI R 50\n1 2 0", ports), std::invalid_argument);
    CHECK_THROWS_AS(em_component_snp("# Hz S RI R 50\n1 .2", ports), std::invalid_argument);
    CHECK(std::abs(em_component_snp("# MHz S DB R 50\n2400 -20 0", ports)[0].s[0][0] - .1) < 1e-12);
}
} // namespace
