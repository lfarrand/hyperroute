// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_port.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <fstream>
#include <locale>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;
constexpr double speed = 299792458.0;
constexpr double vacuum_z = speed * 1.25663706212e-6;

FieldMesh plates(std::size_t nx = 1, std::size_t ny = 1, std::size_t nz = 1,
                 double length = 250, double width = 250, double height = 250) {
    FieldMesh m;
    m.pass = true;
    m.conductors = {"J1.1 SIG", "J1.2 GND"};
    for (std::size_t x = 0; x <= nx; ++x) m.x.push_back(length * x / nx);
    for (std::size_t y = 0; y <= ny; ++y) m.y.push_back(width * y / ny);
    for (std::size_t z = 0; z <= nz; ++z) m.z.push_back(height * z / nz);
    for (std::size_t x = 0; x < nx; ++x)
        for (std::size_t y = 0; y < ny; ++y) {
            m.copper.push_back({x, y, 0, 0, false});
            m.copper.push_back({x, y, nz, 1, false});
        }
    return m;
}

FdtdRequest duration(std::size_t steps = 32000) {
    FdtdRequest r;
    r.magnetic_symmetry = {true, true, false};
    r.steps = r.step_limit = steps;
    return r;
}

FdtdPort feed() {
    return {{0, 0}, {1, 1}, FdtdDirection::positive_x, 0, {0, 1}, 50, {},
            {1.6e9, 2.4e9, FdtdLoss::conductivity}, {1.6e9, 2e9, 2.4e9}};
}

TEST_CASE("A small gap gives the specified load reflection at the feed plane", "[fdtd_port]") {
    for (const FdtdLoad load : {FdtdLoad{}, FdtdLoad{0}, FdtdLoad{50}, FdtdLoad{100},
                                FdtdLoad{{}, 8e-9}, FdtdLoad{{}, 0, 3e-12}, FdtdLoad{75, 8e-9, 3e-12}}) {
        auto p = feed();
        p.load = load;
        CAPTURE(load.ohms.value_or(-1), load.henry, load.farad);
        const auto r = solve_fdtd_port(plates(), duration(), p);
        CAPTURE(r.peak_j, r.residual_j);
        REQUIRE(r.converged);
        CHECK(r.residual_j <= 1e-12 * r.peak_j);
        for (const auto& b : r.bins) {
            CAPTURE(b.hz, b.incident_w, b.accepted_w);
            REQUIRE(b.s11);
            CHECK(std::abs(*b.s11) <= 1 + 1e-6);
            CHECK(b.incident_w > 0);
            const Complex jw(0, turn * b.hz);
            Complex y = jw * load.farad;
            if (load.henry) y += 1.0 / (jw * load.henry);
            if (load.ohms && *load.ohms) y += 1 / *load.ohms;
            const Complex expected = load.ohms == 0 ? -1.0 : (1.0 - p.z0 * y) / (1.0 + p.z0 * y);
            CHECK(std::abs(*b.s11 - expected) <= 0.01);
            CHECK(std::abs(b.accepted_w / b.incident_w - (1 - std::norm(*b.s11))) < 1e-8);
            // The source voltage at the half step has a known phase.
            const double delay = 8 / (turn * 0.4e9);
            const auto source = b.voltage + p.z0 * b.current;
            CHECK(std::abs(std::arg(source * std::polar(1.0, turn * delay * b.hz))) < 1e-10);
            REQUIRE(b.strips.size() == 2);
            for (const auto& strip : b.strips) {
                CHECK(std::abs(strip.voltage - b.voltage) < 1e-12);
                CHECK(std::abs(2.0 * strip.current - b.current) < 1e-12);
                CHECK(std::abs(2 * strip.accepted_w - b.accepted_w) < 1e-12);
            }
        }
    }
}

TEST_CASE("Both loss models give the specified loss at the centre frequency", "[fdtd_port]") {
    auto b = feed().band;
    FieldLayer material{"core", "test", 0, 1000, 4, 0.06};
    for (auto model : {FdtdLoss::conductivity, FdtdLoss::debye}) {
        b.model = model;
        CHECK(std::abs(fdtd_permittivity(material, b, 2e9) - Complex(4, -0.24)) < 1e-12);
        const auto low = fdtd_permittivity(material, b, b.low_hz);
        const auto high = fdtd_permittivity(material, b, b.high_hz);
        CHECK(low.imag() < 0);
        CHECK(high.imag() < 0);
        if (model == FdtdLoss::conductivity) {
            CHECK(std::abs(low.imag() / high.imag() - 1.5) < 1e-12);
        } else {
            CHECK(low.real() > high.real());
            CHECK(std::abs(low.imag() - high.imag()) < 0.01);
        }
    }
    CHECK_THROWS_AS(fdtd_permittivity(material, b, 3e9), std::invalid_argument);
    material.loss_tangent = 0.9;
    CHECK_THROWS_AS(fdtd_permittivity(material, b, 2e9), std::invalid_argument);
}

TEST_CASE("A shorted parallel plate line gives the specified attenuation", "[fdtd_port]") {
    // The electric wall at the far end shorts the line. Use a vertical
    // copper cell at 100 mm and put the outer symmetry plane one cell later.
    for (auto model : {FdtdLoss::conductivity, FdtdLoss::debye}) {
        std::vector<Complex> coarse;
        for (std::size_t scale : {1, 2}) {
            auto p = feed();
            p.band.model = model;
            p.ground.z = scale;
            if (scale == 2) p.strips.push_back(2);
            const auto n = 100 * scale;
            auto m = plates(n + 1, scale, scale, 1000.0 * (n + 1) / scale, 1000 * vacuum_z / 100, 1000);
            for (std::size_t y = 0; y < scale; ++y)
                for (std::size_t z = 0; z < scale; ++z)
                    m.copper.push_back({n, y, z, 1, true});
            m.layers.push_back({"core", "test", 0, 1000, 4, 0.06});
            const auto r = solve_fdtd_port(m, duration(16000 * scale), p);
            CAPTURE(scale, r.dt, r.peak_j, r.residual_j);
            REQUIRE(r.converged);
            std::size_t i = 0;
            for (const auto& b : r.bins) {
                REQUIRE(b.s11);
                // Change the reference to the complex line impedance.
                const auto index = std::sqrt(fdtd_permittivity(m.layers.front(), p.band, b.hz));
                const auto z = 100.0 / index;
                const auto reflection = (b.voltage - z * b.current) / (b.voltage + z * b.current);
                const auto gamma = Complex(0, turn * b.hz / speed) * index;
                const double alpha = -std::log(std::abs(reflection)) / 0.2;
                CAPTURE(b.hz, alpha, gamma);
                CHECK(std::abs(alpha / gamma.real() - 1) < 0.05);
                CHECK(std::abs(reflection + std::exp(-0.2 * gamma)) < 0.015);
                if (scale == 1) coarse.push_back(*b.s11);
                else CHECK(std::abs(*b.s11 - coarse.at(i)) < 0.01);
                ++i;
            }
        }
    }
}

TEST_CASE("A rounded pad and a blocked edge limit the drive to live strips", "[fdtd_port]") {
    auto m = plates(4, 4, 1, 1000, 1000);
    // Sample a circular pad at cell centres. At x = 0 only the two
    // central cells touch the feed plane.
    std::erase_if(m.copper, [](auto cell) {
        return !cell.z && std::hypot(cell.x - 1.5, cell.y - 1.5) > 2;
    });
    auto p = feed();
    p.strips = {0, 1, 2, 3, 4};
    p.load.ohms = 50;
    const auto r = solve_fdtd_port(m, duration(), p);
    CHECK(r.blocked == std::vector<std::size_t>{0, 4});
    const auto& bin = r.bins.at(1);
    REQUIRE(bin.strips.size() == 3);
    CHECK(bin.strips.front().node == 1);
    CHECK(bin.strips.back().node == 3);
    CHECK(bin.incident_w > 0);
    CHECK(bin.accepted_w > 0);
    // A vertical link also blocks the two edges at its ends.
    m.copper.push_back({0, 1, 0, 0, true});
    const auto blocked = solve_fdtd_port(m, duration(20), p);
    REQUIRE(blocked.bins.front().strips.size() == 1);
    CHECK(blocked.bins.front().strips.front().node == 3);
    p.strips = {0, 1, 2, 4};
    CHECK_THROWS_AS(solve_fdtd_port(m, duration(), p), std::invalid_argument);
}

TEST_CASE("An unresolved port or an invalid band stops the calculation", "[fdtd_port]") {
    auto p = feed();
    auto r = duration();
    SECTION("Wrong return") { p.ground.conductor = p.signal.conductor; }
    SECTION("Missing conductor") { p.signal.conductor = 9; }
    SECTION("No contact") { std::swap(p.signal.conductor, p.ground.conductor); }
    SECTION("Wrong direction") { p.direction = FdtdDirection::negative_x; }
    SECTION("Duplicate strip") { p.strips.push_back(0); }
    SECTION("In the absorber") { r.magnetic_symmetry[0] = false; r.cpml[0] = 1; }
    SECTION("Wrong impedance") { p.z0 = 0; }
    SECTION("Active load") { p.load.ohms = -1; }
    SECTION("Out of band") { p.frequencies_hz.push_back(3e9); }
    SECTION("Duplicate frequency") { p.frequencies_hz.push_back(2.4e9); }
    SECTION("Above Nyquist") { p.pulse_sigma_hz = 1e12; }
    SECTION("Seed field") { r.initial.push_back({{0, 0, 0, FdtdSite::Ez}, 1}); }
    CHECK_THROWS_AS(solve_fdtd_port(plates(), r, p), std::invalid_argument);
}

TEST_CASE("A short record or weak incident spectrum prevents export", "[fdtd_port]") {
    auto p = feed();
    auto r = duration();
    r.step_limit = 8000;
    auto incomplete = solve_fdtd_port(plates(), r, p);
    CHECK_FALSE(incomplete.converged);
    CHECK(incomplete.residual_j > 0);
    CHECK(incomplete.bins.front().state == FdtdBinState::truncated);
    CHECK_FALSE(incomplete.bins.front().s11);
    CHECK_THROWS_AS(incomplete.json(), std::invalid_argument);
    r = duration(15000);
    CHECK_FALSE(solve_fdtd_port(plates(), r, p).converged);
    // The requested duration includes the pulse and three more periods.
    // A large capacitance still holds charge at the end of that interval.
    p.load.farad = 1e-9;
    const auto charged = solve_fdtd_port(plates(), duration(), p);
    CHECK_FALSE(charged.converged);
    CHECK(charged.residual_j > charged.peak_j * 1e-12);
    CHECK_FALSE(charged.bins.front().s11);
    p.load.farad = 0;
    p.pulse_sigma_hz = 50e6;
    auto weak = solve_fdtd_port(plates(), duration(130000), p);
    REQUIRE(weak.converged);
    CHECK(weak.bins.at(1).state == FdtdBinState::valid);
    CHECK(weak.bins.front().state == FdtdBinState::weak);
    CHECK_FALSE(weak.bins.front().s11);
    CHECK_THROWS_AS(weak.json(), std::invalid_argument);
}

TEST_CASE("A second reader recovers the reference and complex samples", "[fdtd_port]") {
    auto p = feed();
    p.direction = FdtdDirection::negative_y;
    p.plane = 1;
    p.z0 = 75;
    p.load.ohms = 25;
    p.band.model = FdtdLoss::debye;
    auto r = solve_fdtd_port(plates(), duration(), p);
    const auto twice = solve_fdtd_port(plates(), duration(64000), p);
    REQUIRE(r.converged);
    REQUIRE(twice.converged);
    const auto path = std::filesystem::temp_directory_path() /
        ("kr-port-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".s1p");
    r.write_s1p(path);
    const auto text = r.json();
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(parsed, error));
    CHECK(parsed.obj_val.at("z0_ohm").num_val == p.z0);
    const auto& rows = parsed.obj_val.at("s11_hz_ri").arr_val;
    REQUIRE(rows.size() == p.frequencies_hz.size());
    // An invalid sweep must leave the previous file intact.
    auto invalid = r;
    invalid.bins.back().hz = 3e9;
    CHECK_THROWS_AS(invalid.write_s1p(path), std::invalid_argument);
    invalid = r;
    invalid.bins.front().s11 = 1.006;
    CHECK_THROWS_AS(invalid.json(), std::invalid_argument);
    invalid = r;
    invalid.bins.front().accepted_w = -0.011 * invalid.bins.front().incident_w;
    CHECK_THROWS_AS(invalid.json(), std::invalid_argument);
    std::ifstream in(path);
    in.imbue(std::locale::classic());
    std::string option, unit, parameter, format, reference;
    double impedance = 0.0;
    REQUIRE(static_cast<bool>(in >> option >> unit >> parameter >> format >> reference >> impedance));
    CHECK(option == "#");
    CHECK(unit == "Hz");
    CHECK(parameter == "S");
    CHECK(format == "RI");
    CHECK(reference == "R");
    CHECK(impedance == p.z0);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        double hz = 0.0, re = 0.0, im = 0.0;
        REQUIRE(static_cast<bool>(in >> hz >> re >> im));
        CHECK(hz == p.frequencies_hz.at(i));
        CHECK(Complex(re, im) == r.bins.at(i).s11.value());
        CHECK(std::abs(Complex(re, im) - twice.bins.at(i).s11.value()) < 1e-10);
        CHECK(rows[i].arr_val.at(0).num_val == hz);
        CHECK(rows[i].arr_val.at(1).num_val == re);
        CHECK(rows[i].arr_val.at(2).num_val == im);
    }
    CHECK_FALSE(static_cast<bool>(in >> option));
    in.close();
    CHECK(std::filesystem::remove(path));
}

}  // namespace
