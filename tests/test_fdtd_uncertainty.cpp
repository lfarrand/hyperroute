// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_uncertainty.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>

namespace {
using namespace kr;
using Coupons = std::array<RfCoupon, 2>;
const Coupons bend{{{"straight", "layout-a", "SMA"}, {"bend", "layout-b", "SMA"}}};
const Coupons antenna{{{"patch", "patch-1", "SMA"}, {"board antenna", "board-2", "SMA"}}};

RfSetup setup(double step = 5e6) {
    RfSetup s;
    s.material_hash = "FR4-stack";
    s.source_hash = "gap-J1";
    s.plane = "J1 edge";
    s.plane_um = 125;
    s.calibration_id = "SOL-001";
    s.z0 = 50;
    s.low_hz = 1.9e9;
    s.high_hz = 2.1e9;
    for (double hz = s.low_hz; hz <= s.high_hz; hz += step) s.hz.push_back(hz);
    s.limits = {0.01, 0.02, 0.01, step};
    return s;
}

RfStudy study(const Coupons& coupons, const RfSetup& s = setup()) {
    return {coupons, s, {100, 50, 25}, {500, 1000}, {1e-8, 2e-8}};
}

// Analytic sweeps let each test move one resonance or change just the
// imaginary component. These are not measurements of manufactured boards.
RfSample response(const RfRun& run, double centre, double imag = 0) {
    const auto& s = run.setup;
    const auto& g = run.grid;
    FdtdReflection r{};
    r.converged = true;
    r.dt = 1e-14;
    r.band = {s.low_hz, s.high_hz, s.loss};
    r.z0 = s.z0;
    for (double f : s.hz) {
        FdtdBin b{f, FdtdBinState::valid, {}};
        b.s11 = std::complex<double>(0.1 + std::abs(f - centre) / 2e9, imag);
        b.incident_w = 1;
        b.accepted_w = 1 - std::norm(*b.s11);
        r.bins.push_back(b);
    }
    FieldMeshRequest input;
    input.pitch = g.pitch_um;
    input.air = g.air_um;
    input.shift = {g.shift_cells, g.shift_cells};
    input.duration_s = g.duration_s;
    FieldMesh mesh;
    mesh.pass = true;
    const double offset = (1 + g.shift_cells) * g.pitch_um;
    mesh.x = {-g.air_um, 125, 125 + offset, 325, 325 + g.air_um};
    mesh.y = {-g.air_um, 0, offset, 200, 200 + g.air_um};
    mesh.z = {-g.air_um, 0, 25, 25 + g.air_um};
    FdtdRequest request;
    request.cpml = {1, 1, 1};
    request.steps = request.step_limit = static_cast<std::size_t>(std::ceil(g.duration_s / r.dt));
    FdtdPort port{{0, 1}, {1, 2}, FdtdDirection::positive_x, 1, {1}, s.z0, {}, r.band, s.hz};
    return RfSample::record(run, input, mesh, request, port, std::move(r));
}

RfSample control(const RfRun& run) {
    return response(run, run.coupon == bend[0] ? 2e9 : 2.05e9);
}

VnaMetadata metadata(const RfCoupon& c) {
    return {c, "SOL-001", "J1 edge", "fixed", 125, true, true, true, true, 0.001, 1e6};
}

VnaCapture capture(double imaginary = 0, double centre = 2e9) {
    const auto sample = response({bend[0], setup(), {25, 500, 0, 1e-8}}, centre, imaginary);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "! record\r\n# MHz S RI R 50\r\n";
    for (const auto& b : sample.reflection.bins)
        out << b.hz / 1e6 << " " << b.s11->real() << ' ' << b.s11->imag() << " ! S11\r\n";
    return {"bend.s1p", metadata(bend[0]), out.str()};
}

RfReport compare(VnaCapture first, VnaCapture second) {
    std::array<std::vector<VnaCapture>, 2> repeats;
    repeats[0] = {std::move(first), std::move(second)};
    return study(bend).compare(control, repeats);
}
}  // namespace

TEST_CASE("Bend and straight control must use the same frozen solve", "[fdtd_uncertainty]") {
    auto s = setup();
    const auto frozen = study(bend, s);
    s.plane_um += 25;
    const auto report = frozen.compare(control);
    REQUIRE(report.pairs.size() == 6);
    CHECK(report.lower_resonance == 0);
    CHECK(report.paired_change[2].resonance_shift_hz == 50e6);
    CHECK(std::abs(report.paired_change[2].max_complex_s11 - 0.025) < 1e-12);
    CHECK_THROWS(study(bend, s).compare(control));  // Index 1 is still at 125 um.
    s = setup();
    s.load_ohms = 50;
    CHECK_THROWS(study(bend, s).compare(control));  // The actual port is open.
    CHECK(report.hardware[0].state == VnaState::unverified);
    for (const auto& pair : report.pairs) {
        CHECK(pair[0].recorded.setup.plane_um == 125);
        CHECK(pair[0].recorded.grid == pair[1].recorded.grid);
        CHECK(pair[0].axes == pair[1].axes);
    }
    const auto changed = [&](auto edit) {
        return frozen.compare([&](const RfRun& run) {
            auto sample = control(run);
            if (run.coupon == bend[1]) edit(sample);
            return sample;
        });
    };
    CHECK_THROWS(changed([](auto& a) { a.axes.y[1] += 1; }));
    CHECK_THROWS(changed([](auto& a) { a.axes.cpml[0] = 0; }));
    CHECK_THROWS(changed([](auto& a) { a.axes.magnetic_symmetry[2] = true; }));
    CHECK_THROWS(changed([](auto& a) { a.recorded.coupon.geometry_hash = "other"; }));
    CHECK_THROWS(changed([](auto& a) { a.recorded.setup.material_hash += "x"; }));
    CHECK_THROWS(changed([](auto& a) { a.recorded.setup.source_hash += "x"; }));
    CHECK_THROWS(changed([](auto& a) { a.recorded.setup.limits.repeat_s11 *= 2; }));
    CHECK_THROWS(changed([](auto& a) { a.recorded.setup.plane_um += 5; }));
    CHECK_THROWS(changed([](auto& a) { a.recorded.grid.duration_s *= 2; }));
    CHECK_THROWS(changed([](auto& a) { a.reflection.bins[0].hz += 1; }));
    CHECK_THROWS(changed([](auto& a) { a.reflection.bins[0].s11.reset(); }));
    CHECK_THROWS(changed([](auto& a) { a.reflection.converged = false; }));
}

TEST_CASE("A paired change cannot substitute another boundary or time step for a mesh",
          "[fdtd_uncertainty]") {
    const auto changed = [](auto edit) {
        return study(bend).compare([&](const RfRun& run) {
            auto a = control(run);
            edit(a, run.grid);
            return a;
        });
    };
    CHECK_THROWS(changed([](auto& a, const auto& g) {
        if (g.pitch_um == 50) a.axes.launch.strips_um[0] += 10;
    }));
    CHECK_THROWS(changed([](auto& a, const auto& g) {
        if (g.pitch_um == 50) {
            a.axes.x[2] = 225;
            a.axes.y[2] = 100;
            a.axes.dt = a.reflection.dt = 5e-15;
        }
    }));
    CHECK_THROWS(changed([](auto& a, const auto&) { a.axes.cpml[0] = 0; }));
    CHECK_THROWS(changed([](auto& a, const auto&) { a.axes.magnetic_symmetry[0] = true; }));
    CHECK_THROWS(changed([](auto& a, const auto&) { a.axes.x[2] = a.axes.x[1]; }));
    CHECK_THROWS(changed([](auto& a, const auto& g) {
        if (g.air_um == 1000) a.axes.y.back() -= 500;
    }));
    CHECK_THROWS(changed([](auto& a, const auto& g) {
        if (g.shift_cells) a.axes.z[1] += 1;
    }));
    CHECK_THROWS(changed([](auto& a, const auto& g) {
        if (g.duration_s > 1e-8) a.axes.y[2] += 1;
    }));
}

TEST_CASE("Patch and board antenna vary one grid input at a time", "[fdtd_uncertainty]") {
    const auto solve = [](const RfRun& run) {
        const auto& g = run.grid;
        const double shift = g.pitch_um == 100 ? 30e6 : g.pitch_um == 50 ? 5e6 :
                             g.air_um == 1000 ? -10e6 : g.shift_cells ? 10e6 :
                             g.duration_s > 1e-8 ? -5e6 : 0;
        return response(run, (run.coupon == antenna[0] ? 2.02e9 : 2e9) + shift);
    };
    const std::array<RfGrid, 6> expected{{
        {100, 500, 0, 1e-8}, {50, 500, 0, 1e-8}, {25, 500, 0, 1e-8},
        {25, 1000, 0, 1e-8}, {25, 500, 0.5, 1e-8}, {25, 500, 0, 2e-8}}};
    for (int repeat = 0; repeat < 2; ++repeat) {
        const auto report = study(antenna).compare(solve);
        REQUIRE(report.pairs.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            for (const auto& sample : report.pairs[i]) CHECK(sample.recorded.grid == expected[i]);
        for (const auto& r : report.numerical) {
            CHECK(r.claim);
            CHECK(r.spread.resonance_shift_hz == 40e6);
            CHECK(std::abs(r.spread.max_complex_s11 - 0.02) < 1e-12);
            CHECK(r.last_refinement.resonance_shift_hz == -5e6);
            CHECK(std::abs(r.last_refinement.max_complex_s11 - 0.0025) < 1e-12);
        }
        CHECK_FALSE(report.lower_resonance);
    }
}

TEST_CASE("Last refinement and sampling limits withhold a claim independently", "[fdtd_uncertainty]") {
    const auto check = [](double shift, double imag) {
        return study(bend).compare([&](const RfRun& run) {
            const bool fine = run.grid.pitch_um == 25;
            return response(run, (run.coupon == bend[0] ? 2.05e9 : 1.95e9) +
                                 (fine ? shift : 0), fine ? imag : 0);
        });
    };
    CHECK(check(0, 0.02).lower_resonance == 1);
    CHECK_FALSE(check(0, 0.0201).numerical[0].claim);
    CHECK_FALSE(check(25e6, 0).numerical[0].claim);
    CHECK_FALSE(check(25e6, 0).lower_resonance);
    CHECK_FALSE(study(bend, setup(50e6)).compare(control).numerical[0].claim);
    auto s = setup();
    s.limits.max_step_hz = 1e6;
    CHECK_THROWS(study(bend, s));
    s = setup();
    s.limits.complex_s11 = 0.03;
    CHECK_THROWS(study(bend, s));
    CHECK_THROWS(study(bend).compare([](const RfRun& run) { return response(run, 1.9e9); }));
}

TEST_CASE("Hardware error and raw repeat uncertainty stay separate from mesh spread", "[fdtd_uncertainty]") {
    const auto first = capture(0, 2.005e9);
    const auto path = std::filesystem::temp_directory_path() /
        ("kr-vna-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".s1p");
    std::ofstream(path, std::ios::binary) << first.raw;
    const auto file = VnaCapture::read(path, first.metadata);
    REQUIRE(std::filesystem::remove(path));
    const auto missing = VnaCapture::read(path, first.metadata);
    const auto unavailable = compare(file, missing).hardware[0];
    CHECK(unavailable.state == VnaState::unverified);
    CHECK(unavailable.reason == "Cannot open VNA capture");
    CHECK(unavailable.captures.back().path == path);
    auto next = capture(0.004, 2.005e9);
    next.metadata.cable = "moved";
    const auto report = compare(file, next);
    const auto& h = report.hardware[0];
    REQUIRE(h.state == VnaState::within_limits);
    REQUIRE(h.captures.size() == 2);
    CHECK(h.captures[0].raw == first.raw);
    CHECK(h.captures[0].metadata.bound_hz == 1e6);
    CHECK(h.captures[1].metadata.bound_s11 == 0.001);
    CHECK(h.cable_moved);
    CHECK(std::abs(h.max_sample_variance - 8e-6) < 1e-14);
    CHECK(std::abs(h.repeat_spread - 0.004) < 1e-12);
    REQUIRE(h.error.size() == 2);
    CHECK(h.error[0].resonance_shift_hz == 5e6);
    REQUIRE(h.upper_bound.size() == 2);
    CHECK(h.upper_bound[0].resonance_shift_hz == 11e6);
    CHECK(h.upper_bound[1].max_complex_s11 == h.error[1].max_complex_s11 + 0.001);
    const auto near = capture(0, 2.015e9);
    CHECK(compare(near, near).hardware[0].state == VnaState::outside_limits);
    CHECK(std::abs(h.error[1].max_complex_s11 - std::hypot(0.0025, 0.004)) < 1e-12);
    CHECK(report.numerical[0].spread.max_complex_s11 == 0);
    CHECK(report.numerical[0].last_refinement.resonance_shift_hz == 0);
    next.metadata.bound_s11 = 0.02;
    CHECK(compare(first, next).hardware[0].state == VnaState::outside_limits);
    auto moved = capture(0.012);
    moved.metadata.cable = "moved";
    const auto rejected = compare(capture(), moved);
    CHECK(rejected.hardware[0].state == VnaState::rejected);
    CHECK(rejected.hardware[0].reason.find("Cable") != std::string::npos);
    CHECK(rejected.hardware[0].repeat_spread == 0.012);
    CHECK(rejected.hardware[0].error.empty());
    CHECK(rejected.numerical[0].claim);
}

TEST_CASE("Invalid bench records remain unverified with their original bytes", "[fdtd_uncertainty]") {
    const auto invalid = [](auto edit) {
        auto next = capture();
        edit(next);
        const auto h = compare(capture(), next).hardware[0];
        CHECK(h.state == VnaState::unverified);
        CHECK(h.captures.back().raw == next.raw);
        CHECK(h.error.empty());
        CHECK_FALSE(h.reason.empty());
        return h.reason;
    };
    CHECK(invalid([](auto& c) { c.metadata.plane_um += 25; }).find("plane") != std::string::npos);
    invalid([](auto& c) { c.metadata.calibration_id = "SOL-002"; });
    invalid([](auto& c) { c.metadata.coupon = bend[1]; });
    invalid([](auto& c) { c.metadata.fixture_removed = false; });
    invalid([](auto& c) { c.metadata.shorted = false; });
    invalid([](auto& c) { c.metadata.bound_hz = -1; });
    invalid([](auto& c) { c.raw += "1234 1\n"; });
    invalid([](auto& c) { c.raw += "nan 0 0\n"; });
    invalid([](auto& c) { c.raw.replace(c.raw.find("1900"), 4, "1901"); });
    invalid([](auto& c) { c.raw.replace(c.raw.find("50"), 2, "75"); });
    invalid([](auto& c) { c.raw.clear(); });
    invalid([](auto& c) { c.raw.insert(c.raw.find("1900") + 4, "\n"); });
    invalid([](auto& c) { c.raw = capture(2).raw; });
    invalid([](auto& c) { c.path = "wrong.s2p"; });
}

namespace {
const Coupons lines{{{"short", "open-a", "SMA", 0.1}, {"long", "open-b", "SMA", 2.1}}};

VnaCapture open_line(const RfCoupon& c, bool two_port) {
    const auto s = setup();
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << (two_port ? "# GHz S DB R 50\n" : "# Hz S MA R 50\n");
    for (double hz : s.hz) {
        const double launch = 35 * std::cos(hz / 1e8);
        const double angle = std::remainder(launch - 720 * hz * c.length_m / 2e8, 360.);
        if (two_port) out << hz / 1e9 << " -1 " << angle << " -30 0\n-30 0 -40 0\n";
        else out << hz << " 1 " << angle << '\n';
    }
    return VnaCapture{two_port ? "long.S2P" : "short.s1p", metadata(c), out.str()};
}
}  // namespace

TEST_CASE("Two open lines cancel the launcher and recover one-way delay across phase wraps",
          "[fdtd_uncertainty]") {
    const auto open = study(lines);
    auto a = open_line(lines[0], false), b = open_line(lines[1], true);
    const auto d = open.delay(a, b, 12e-9);
    CHECK(std::abs(d.delay_s - 10e-9) < 1e-20);
    CHECK(std::abs(d.seconds_per_m - 5e-9) < 1e-20);
    CHECK_THROWS(open.delay(a, b, 50e-9));
    CHECK_THROWS(open.delay(b, a, 12e-9));
    std::swap(a.metadata.coupon, b.metadata.coupon);
    CHECK_THROWS(open.delay(b, a, 12e-9));
    std::swap(a.metadata.coupon, b.metadata.coupon);
    b.metadata.cable = "moved";
    CHECK_THROWS(open.delay(a, b, 12e-9));
    b.metadata.cable = a.metadata.cable;
    b.metadata.plane = "connector";
    CHECK_THROWS(open.delay(a, b, 12e-9));
    auto changed = lines;
    changed[1].launcher = "other";
    CHECK_THROWS(study(changed));
}

// Build the same physical artwork at each pitch. Keep the feed and board
// edges on mesh nodes. Classify copper by cell centre, as for the dielectric.
namespace {
RfSample field(const RfRun& run) {
    const auto& g = run.grid;
    const auto& s = run.setup;
    FieldMeshRequest input;
    input.pitch = g.pitch_um;
    input.air = g.air_um;
    input.shift = {g.shift_cells, g.shift_cells};
    input.duration_s = g.duration_s;
    input.refine = false;
    FieldMesh m;
    m.pass = true;
    m.conductors = {"SIG", "GND"};
    m.layers = {{"core", "coupon", 0, 1000, 4, 0.1}};
    m.outlines = {{{0, 0}, {12000, 0}, {12000, 8000}, {0, 8000}}};
    const bool corner = run.coupon.id == "corner";
    const bool slot = run.coupon.id == "slot";
    const bool patch = run.coupon.id == "patch" || slot;
    if (slot) m.cutouts.push_back(Shape::rect(6000, 0, 10000, 3000));
    const auto axis = [&](double end, double feed, double shift) {
        std::vector<double> a{0, end, feed};
        for (int k = 1; k <= 3; ++k) {
            a.push_back(-k * g.air_um / 3);
            a.push_back(end + k * g.air_um / 3);
        }
        for (double v = (shift ? shift : 1) * g.pitch_um; v < end; v += g.pitch_um)
            a.push_back(v);
        std::sort(a.begin(), a.end());
        a.erase(std::unique(a.begin(), a.end()), a.end());
        return a;
    };
    m.x = axis(12000, 2000, g.shift_cells);
    m.y = axis(8000, 4000, g.shift_cells);
    m.z = axis(1000, 0, 0);
    const auto index = [](const auto& a, double v) {
        return static_cast<std::size_t>(std::find(a.begin(), a.end(), v) - a.begin());
    };
    const auto top = index(m.z, 0), bottom = index(m.z, 1000);
    for (std::size_t i = 1; i < m.x.size(); ++i)
        for (std::size_t j = 1; j < m.y.size(); ++j) {
            const double x = (m.x[i - 1] + m.x[i]) / 2, y = (m.y[j - 1] + m.y[j]) / 2;
            if (x < 0 || x >= 12000 || y < 0 || y >= 8000) continue;
            if (slot && x >= 6000 && x < 10000 && y < 3000) continue;
            m.copper.push_back({i - 1, j - 1, bottom, 1, false});
            if ((x >= 1000 && x < (corner ? 8000 : 10000) && y >= 3000 && y < 5000) ||
                (corner && x >= 6000 && x < 8000 && y >= 5000 && y < 7000) ||
                (patch && x >= 4000 && x < 10000 && y >= 2000 && y < 6000))
                m.copper.push_back({i - 1, j - 1, top, 0, false});
        }
    FdtdPort port{{0, top}, {1, bottom}, s.direction, index(m.x, 2000), {index(m.y, 4000)}, s.z0, {},
                  {s.low_hz, s.high_hz, s.loss}, s.hz, s.pulse_sigma_hz};
    FdtdRequest r;
    r.cpml = {2, 2, 2};
    r.dt = 9e-13;
    r.steps = r.step_limit = static_cast<std::size_t>(std::ceil(g.duration_s / r.dt));
    auto result = solve_fdtd_port(m, r, port);
    return RfSample::record(run, input, m, r, port, std::move(result));
}

RfSetup field_setup() {
    RfSetup s;
    s.material_hash = "core-1mm-er4-tand0.1";
    s.source_hash = "single-gap-x2-y4";
    s.plane = "feed";
    s.plane_um = 2000;
    s.calibration_id = "SOL-feed";
    s.z0 = 50;
    s.low_hz = 6e9;
    s.high_hz = 26e9;
    s.pulse_sigma_hz = 4e9;
    for (double f = s.low_hz; f <= s.high_hz; f += 50e6) s.hz.push_back(f);
    s.limits = {0.01, 0.02, 0.01, 50e6};
    return s;
}

void record_pair(std::ostream& out, const Coupons& coupons) {
    const auto s = field_setup();
    const RfStudy frozen(coupons, s, {2000, 1500, 1000}, {4500, 6000}, {6e-9, 9e-9});
    const auto report = frozen.compare(field);
    out << R"({"lower_resonance":)";
    if (report.lower_resonance) out << '"' << coupons[*report.lower_resonance].id << '"';
    else out << "null";
    out << R"(,"coupons":[)";
    for (std::size_t c = 0; c < coupons.size(); ++c) {
        if (c) out << ',';
        const auto& a = report.numerical[c];
        REQUIRE(report.hardware[c].state == VnaState::unverified);
        out << R"({"id":")" << coupons[c].id << R"(","bench":"unverified","dips_hz":[)";
        std::vector<double> dips;
        for (const auto& pair : report.pairs) {
            const auto& bins = pair[c].reflection.bins;
            auto dip = std::min_element(bins.begin(), bins.end(), [](const auto& x, const auto& y) {
                return std::abs(*x.s11) < std::abs(*y.s11);
            });
            if (!dips.empty()) out << ',';
            dips.push_back(dip->hz);
            out << dip->hz;
        }
        const auto& last = a.last_refinement;
        CHECK(last.resonance_shift_hz == dips[2] - dips[1]);
        CHECK(a.claim == (std::abs(dips[2] - dips[1]) <= 0.01 * dips[1] &&
                          last.max_complex_s11 <= 0.02));
        out << R"(],"interval_hz":[)" << a.low_hz << ',' << a.high_hz
            << R"(],"spread_hz":)" << a.spread.resonance_shift_hz
            << R"(,"spread_s11":)" << a.spread.max_complex_s11
            << R"(,"shift_hz":)" << last.resonance_shift_hz
            << R"(,"shift_fraction":)" << last.resonance_shift_hz / dips[1]
            << R"(,"max_complex_s11":)" << last.max_complex_s11
            << R"(,"claim":)" << a.claim << '}';
    }
    CHECK_FALSE(report.lower_resonance);
    out << R"(],"paired_shift_hz":[)";
    for (std::size_t i = 0; i < report.paired_change.size(); ++i)
        out << (i ? "," : "") << report.paired_change[i].resonance_shift_hz;
    out << R"(],"paired_max_complex_s11":[)";
    for (std::size_t i = 0; i < report.paired_change.size(); ++i)
        out << (i ? "," : "") << report.paired_change[i].max_complex_s11;
    out << "]}";
}
}  // namespace

TEST_CASE("Reproduce the RF coupon record with the CPU field solver", "[.][rf_record]") {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << std::boolalpha;
    const auto delay = study(lines).delay(open_line(lines[0], false), open_line(lines[1], true), 12e-9);
    REQUIRE(std::abs(delay.delay_s - 10e-9) < 1e-20);
    out << R"({"delay_s":)" << delay.delay_s << R"(,"seconds_per_m":)" << delay.seconds_per_m
        << R"(,"delay_limit_s":1e-20,"expected_delay_s":1e-8,"bench":"unverified")"
        << R"(,"resonance_limit":0.01,"complex_s11_limit":0.02,"pairs":[)";
    record_pair(out, {{{"straight", "strip", "gap"}, {"corner", "right-angle", "gap"}}});
    out << ',';
    record_pair(out, {{{"patch", "rectangle", "gap"}, {"slot", "edge-cutout", "gap"}}});
    out << "]}";
    std::cout << out.str() << '\n';
}
