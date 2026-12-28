// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_multiport_tdr.hpp"
#include "kr/pdn_cavity.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;
constexpr double speed = 299792458.0;
constexpr std::size_t length = 20;

FieldMesh coupon(bool shield = false) {
    FieldMesh m;
    m.pass = true;
    m.conductors = {"TOP", "GND", "BOTTOM"};
    for (std::size_t x = 0; x <= length; ++x) m.x.push_back(1000.0 * x);
    m.y = {0, 1000 * speed * 1.25663706212e-6 / 50};
    m.z = {0, 1000};
    if (shield) m.z.push_back(2000);
    for (std::size_t x = 0; x < length; ++x)
        for (std::size_t z = 0; z < m.z.size(); ++z) m.copper.push_back({x, 0, z, z, false});
    return m;
}

FdtdRequest run() {
    FdtdRequest r;
    r.steps = r.step_limit = 12000;
    r.magnetic_symmetry = {true, true, false};
    return r;
}

FdtdNetworkPort feed(bool far = false) {
    return {{{0, 0}, {1, 1}, far ? FdtdDirection::negative_x : FdtdDirection::positive_x,
             far ? length : 0, {0, 1}, 50, {}, {1.6e9, 2.4e9, FdtdLoss::conductivity},
             {1.6e9, 2e9, 2.4e9}}, 1};
}

TEST_CASE("A terminated parallel plate coupon has unity through gain and the expected phase", "[fdtd_multiport_tdr]") {
    const auto network = solve_fdtd_multiport(coupon(), run(), {feed(), feed(true)}, 1e-6);
    REQUIRE(network.bins.size() == 3);
    for (const auto& b : network.bins) {
        const double angle = turn * b.hz * 0.020 / speed;
        CHECK(std::abs(b.s[0][0]) < 0.005);
        CHECK(std::abs(b.s[1][1]) < 0.005);
        CHECK(std::abs(b.s[0][1] - b.s[1][0]) < 1e-9);
        CHECK(std::abs(b.s[1][0] - std::polar(1.0, -angle)) < 0.02);
        CHECK(b.isolation_floor >= 1e-6);
        // Independent lossless TEM solution in item 407's sample convention.
        const PdnCavitySample reference{b.hz, Complex(0, -50 / std::tan(angle)), Complex(0, -50 / std::sin(angle))};
        const auto z = fdtd_to_z(b, {50, 50});
        REQUIRE(z.ohms[0][0]);
        REQUIRE(z.ohms[1][0]);
        CHECK(std::abs(*z.ohms[0][0] - reference.z11) < 0.1);
        CHECK(std::abs(*z.ohms[1][0] - reference.z21) < 0.1);
    }
}

TEST_CASE("Reversing unequal port references permutes both axes of a reciprocal network", "[fdtd_multiport_tdr]") {
    auto a = feed(), b = feed(true);
    b.gap.z0 = 75;
    const auto m = coupon();
    const auto ab = solve_fdtd_multiport(m, run(), {a, b}, 1e-7);
    const auto ba = solve_fdtd_multiport(m, run(), {b, a}, 1e-7);
    b.polarity = -1;
    const auto reversed = solve_fdtd_multiport(m, run(), {a, b}, 1e-7);
    for (std::size_t k = 0; k < ab.bins.size(); ++k) {
        const auto& s = ab.bins[k].s;
        CHECK(std::abs(s[0][1] - s[1][0]) < 1e-9);
        CHECK(std::abs(s[0][0] - s[1][1]) > 0.1);
        CHECK(std::abs(s[1][1] + 0.2) < 0.005);
        CHECK(std::abs(std::abs(s[1][0]) - std::sqrt(0.96)) < 0.005);
        for (std::size_t i = 0; i < 2; ++i)
            for (std::size_t j = 0; j < 2; ++j) {
                CHECK(std::abs(s[i][j] - ba.bins[k].s[1-i][1-j]) < 1e-10);
                CHECK(reversed.bins[k].s[i][j] == (i == j ? s[i][j] : -s[i][j]));
            }
    }
}

TEST_CASE("A copper sheet isolates a second terminated line", "[fdtd_multiport_tdr]") {
    auto a = feed(), b = feed(true);
    a.gap.signal = b.gap.signal = {1, 1};
    a.gap.ground = b.gap.ground = {2, 2};
    const auto net = solve_fdtd_multiport(coupon(true), run(), {feed(), a, feed(true), b}, 1e-6);
    for (const auto& bin : net.bins) {
        CHECK(std::abs(bin.s[1][0]) < bin.isolation_floor);
        CHECK(std::abs(bin.s[3][0]) < bin.isolation_floor);
        const auto mm = fdtd_mixed_mode(bin, FdtdPairOrder::adjacent);
        CHECK(std::abs(mm.s[1][0]) > 0.98);
        CHECK(std::abs(mm.s[3][2]) > 0.98);
        CHECK(std::abs(mm.s[1][2]) < mm.isolation_floor);
        CHECK(std::abs(mm.s[3][0]) < mm.isolation_floor);
    }
}

TEST_CASE("Debye and conductivity loads dissipate energy during multiport runs", "[fdtd_multiport_tdr]") {
    for (auto model : {FdtdLoss::conductivity, FdtdLoss::debye}) {
        auto m = coupon();
        m.layers.push_back({"core", "test", 0, 1000, 4, 0.06});
        auto a = feed(), b = feed(true);
        a.gap.band.model = b.gap.band.model = model;
        a.gap.z0 = b.gap.z0 = 25;
        const auto net = solve_fdtd_multiport(m, run(), {a,b}, 1e-6);
        CHECK(std::abs(net.bins[1].s[1][0]) < 0.98);
        CHECK(std::abs(net.bins[1].s[1][0]) > 0.92);
    }
}

TEST_CASE("Unsettled, overlapping and invalid ports have no network", "[fdtd_multiport_tdr]") {
    auto m = coupon();
    auto r = run();
    auto a = feed(), b = feed(true);
    SECTION("Short record") { r.steps = 16; }
    SECTION("Time budget") { r.step_limit = 100; }
    SECTION("Overlapping strips") { b = a; }
    SECTION("Wrong conductor") { a.gap.signal.conductor = 2; }
    SECTION("Missing plane") { a.gap.plane = length; }
    SECTION("Unknown polarity") { b.polarity = 0; }
    SECTION("Extra load") { b.gap.load.ohms = 50; }
    SECTION("No strips") { a.gap.strips.clear(); }
    SECTION("Different sweep") { b.gap.frequencies_hz.pop_back(); }
    SECTION("No incident energy at band edge") { a.gap.pulse_sigma_hz = 0.06e9; r.steps = r.step_limit = 30000; }
    CHECK_THROWS_AS(solve_fdtd_multiport(m, r, {a,b}, 1e-6), std::invalid_argument);
}

TEST_CASE("Matrix checks detect coherent gain, complex modes and nonreciprocity", "[fdtd_multiport_tdr]") {
    FdtdScattering b{1e9, {{0.51, -0.51}, {-0.51, 0.51}}, 1e-7};
    CHECK_THROWS_AS(check_fdtd_scattering(b), std::invalid_argument);
    const Complex j(0, 0.5);
    b.s = {{0.5, j}, {j, -0.5}};
    CHECK(std::abs(check_fdtd_scattering(b).sigma_max - 1) < 1e-12);
    b.s = {{0.5, j}, {j, 0.5}};
    CHECK(std::abs(check_fdtd_scattering(b).sigma_max - std::sqrt(0.5)) < 1e-12);
    b.s[0][1] += 0.021;
    CHECK_THROWS_AS(check_fdtd_scattering(b), std::invalid_argument);
    b.s = {{0.1, 0.01}, {0.02, 0.3}};
    CHECK(check_fdtd_scattering(b).reciprocity_error == 0.01);
    CHECK_THROWS_AS(fdtd_mixed_mode(b, FdtdPairOrder::adjacent), std::invalid_argument);
    b.s[0].clear();
    CHECK_THROWS_AS(check_fdtd_scattering(b), std::invalid_argument);
}

TEST_CASE("Mixed mode preserves the signs of both conversion blocks in item 59 order", "[fdtd_multiport_tdr]") {
    FdtdScattering b{1e9, FdtdMatrix(4, std::vector<Complex>(4)), 1e-6};
    b.s[0][1] = b.s[1][0] = 0.8;
    b.s[2][3] = b.s[3][2] = 0.4;
    const auto mm = fdtd_mixed_mode(b, FdtdPairOrder::interleaved);
    CHECK(std::abs(mm.s[1][0] - 0.6) < 1e-12);
    CHECK(std::abs(mm.s[3][2] - 0.6) < 1e-12);
    CHECK(std::abs(mm.s[1][2] - 0.2) < 1e-12);
    CHECK(std::abs(mm.s[3][0] - 0.2) < 1e-12);
    CHECK(mm.isolation_floor == 2e-6);
}

TEST_CASE("S to Z checks conditioning and suppresses unresolved transfer impedance", "[fdtd_multiport_tdr]") {
    FdtdScattering b{1e8, {{0, 1}, {1, 0}}, 1e-12};
    CHECK_THROWS_AS(fdtd_to_z(b, {50,50}), std::invalid_argument);
    b.s = {{0.999999999, 0}, {0, 0}};
    CHECK_THROWS_AS(fdtd_to_z(b, {50,50}), std::invalid_argument);
    b.isolation_floor = 1e-4;
    b.s = {{0.9999, 0}, {0, 0.9999}};
    CHECK_THROWS_AS(fdtd_to_z(b, {50,50}), std::invalid_argument);
    b.s = {{0, 1e-6}, {1e-6, 0}};
    const auto quiet = fdtd_to_z(b, {50, 75});
    CHECK_FALSE(quiet.ohms[1][0]);
    REQUIRE(quiet.ohms[1][1]);
    CHECK(std::abs(*quiet.ohms[1][1] - 75.0) < 1e-6);
    b.s = {{0, 0.5}, {0.5, 0}};
    const auto z = fdtd_to_z(b, {25, 100});
    CHECK(std::abs(z.condition - 3) < 1e-12);
    REQUIRE(z.ohms[1][0]);
    CHECK(std::abs(*z.ohms[1][0] - 200.0 / 3) < 1e-10);
}

std::vector<FdtdScattering> spectrum(double rho, double delay) {
    std::vector<FdtdScattering> bins;
    for (int k = 1; k <= 80; ++k) {
        const double hz = 1e8 * k;
        bins.push_back({hz, {{std::polar(rho, -turn * hz * delay)}}, 1e-8});
    }
    return bins;
}

TEST_CASE("A matched line gives a flat TDR, with no distance without a known speed", "[fdtd_multiport_tdr]") {
    const auto tdr = fdtd_tdr(spectrum(0, 0), 0, 50, 0, FdtdWindow::rectangular, {});
    CHECK_FALSE(tdr.resolution_m);
    CHECK(tdr.rise_s > 0);
    REQUIRE_FALSE(tdr.samples.empty());
    for (const auto& s : tdr.samples) {
        CHECK_FALSE(s.distance_m);
        REQUIRE(s.ohms);
        CHECK(*s.ohms == 50);
    }
}

TEST_CASE("A 50 to 75 ohm step at 20 cm is inside one measured resolution interval", "[fdtd_multiport_tdr]") {
    const auto bins = spectrum(0.2, 2e-9);
    const auto tdr = fdtd_tdr(bins, 0, 50, 0.2, FdtdWindow::hann, 2e8);
    CHECK(tdr.assumed_dc == 0.2);
    CHECK(tdr.window == FdtdWindow::hann);
    CHECK(tdr.alias_period_s == 1e-8);
    CHECK(tdr.time_limit_s == 5e-9);
    REQUIRE(tdr.resolution_m);
    CHECK(*tdr.resolution_m == 1e8 * tdr.rise_s);
    CHECK(*tdr.resolution_m < 0.02);
    CHECK(tdr.rise_s > fdtd_tdr(bins, 0, 50, 0.2, FdtdWindow::rectangular, 2e8).rise_s);
    const auto step = std::find_if(tdr.samples.begin(), tdr.samples.end(),
                                   [](const auto& point) { return point.reflection >= 0.1; });
    REQUIRE(step != tdr.samples.end());
    REQUIRE(step->distance_m);
    CHECK(std::abs(*step->distance_m - 0.20) < *tdr.resolution_m);
    REQUIRE(tdr.samples.front().ohms);
    REQUIRE(tdr.samples.back().ohms);
    CHECK(std::abs(*tdr.samples.front().ohms - 50) < 0.02);
    CHECK(std::abs(*tdr.samples.back().ohms - 75) < 0.02);
    const auto open = fdtd_tdr(spectrum(1, 0), 0, 50, 1, FdtdWindow::hann, 2e8);
    CHECK_FALSE(open.samples.back().ohms);
}

TEST_CASE("The TDR transform never fills a gap in the sweep", "[fdtd_multiport_tdr]") {
    auto b = spectrum(0.2, 2e-9);
    SECTION("First bin absent") { b.erase(b.begin()); }
    SECTION("Internal bin absent") { b.erase(b.begin() + 20); }
    SECTION("Repeated bin") { b[12].hz = b[11].hz; }
    SECTION("Too few bins") { b.resize(2); }
    SECTION("Unknown noise floor") { b[3].isolation_floor = 0; }
    CHECK_THROWS_AS(fdtd_tdr(b, 0, 50, 0.2, FdtdWindow::hann, 2e8), std::invalid_argument);
}

std::string contents(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    REQUIRE(input.good());
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

TEST_CASE("Touchstone and the JSON record retain order, polarity, reference and precision", "[fdtd_multiport_tdr]") {
    auto p = feed(), q = feed(true);
    p.gap.frequencies_hz = q.gap.frequencies_hz = {2e9};
    q.polarity = -1;
    FdtdNetwork net{{p,q}, {{2e9, {{0.1, Complex(0, 0.2)}, {Complex(0, 0.21), -0.3}}, 1e-7}}};
    const auto base = std::filesystem::temp_directory_path() /
                      ("kr542-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto snp = base.string() + ".s2p", json = base.string() + ".json";
    net.write_snp(snp);
    const auto text = contents(snp);
    CHECK(text.starts_with("# Hz S RI R 50\n! isolation_floor "));
    std::istringstream values(text.substr(text.find('\n', text.find('\n') + 1) + 1));
    double f, re, im;
    REQUIRE(values >> f);
    CHECK(f == 2e9);
    for (const auto& expected : {Complex(0.1), Complex(0, 0.21), Complex(0, 0.2), Complex(-0.3)}) {
        REQUIRE(values >> re >> im);
        CHECK(Complex(re, im) == expected);
    }
    net.write_snp(snp);
    CHECK(contents(snp) == text);
    CHECK(contents(json) == net.json() + "\n");
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(net.json()).parse(parsed, error));
    const auto& ports = parsed.obj_val.at("ports").arr_val;
    REQUIRE(ports.size() == 2);
    CHECK(ports[1].obj_val.at("port").num_val == 2);
    CHECK(ports[1].obj_val.at("polarity").num_val == -1);
    CHECK(ports[1].obj_val.at("plane_node").num_val == length);
    CHECK(ports[1].obj_val.at("z0_ohm").num_val == 50);
    CHECK(parsed.obj_val.at("bins").arr_val.at(0).obj_val.at("isolation_floor").num_val == 1e-7);
    net.ports[1].gap.z0 = 75;
    net.write_snp(snp);
    CHECK(contents(snp).find("[Reference] 50 75\n") != std::string::npos);
    CHECK(contents(snp).find("[Two-Port Data Order] 21_12") != std::string::npos);
    CHECK_THROWS_AS(net.write_snp(base.string() + ".s4p"), std::invalid_argument);
    net.ports = {p,q,p,q};
    net.bins[0].s = FdtdMatrix(4, std::vector<Complex>(4));
    net.bins[0].s[0][1] = 0.01;
    const auto four = base.string() + ".s4p";
    net.write_snp(four);
    CHECK(contents(four).find("2000000000 0 0 0.01 0") != std::string::npos);
    net.bins[0].s[0][1] = 0.5;
    CHECK_THROWS_AS(net.write_snp(four), std::invalid_argument);
    std::filesystem::remove(snp);
    std::filesystem::remove(four);
    std::filesystem::remove(json);
}
}  // namespace
