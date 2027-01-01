// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/field_dataset_pipeline.hpp"
#include "kr/em3d_eigenmode.hpp"
#include "kr/em3d_electrothermal.hpp"
#include "kr/em3d_field_slices.hpp"
#include "kr/fdtd_cpu.hpp"
#include "kr/input_sha256.hpp"
#include "kr/magnetics_mqs_fem.hpp"
#include "kr/moisture_hygro_fem.hpp"
#include "kr/thermal_transient_nl.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::field;
using enum Operation;
using Invalid = std::invalid_argument;
constexpr double pi = std::numbers::pi;

Node source(Dataset d) {
    return Node{solution, {}, std::move(d)};
}

double integral(const Dataset& data) {
    double result = 0;
    for (const auto& s : data.samples)
        for (double v : s.E) result += s.weight * v * v;
    return result;
}

TEST_CASE("Signed mirror planes and sectors preserve all polar and axial components", "[dataset]") {
    Sample s{{.5, .5, 0}, 1};
    s.E = s.J = s.u = s.q = s.H = s.B = {1, 2, 3};
    std::vector<Node> g{source({{s}, Bounds{{0, 0, -.5}, {1, 1, .5}}}),
                        Node{mirror, {0}}, Node{mirror, {1}, {}, 1}};
    for (int px : {-1, 1}) {
        for (int py : {-1, 1}) {
            g[1].parity = px;
            g[2].parity = py;
            auto cube = evaluate(g, 2);
            REQUIRE(cube.samples.size() == 4);
            CHECK(std::abs(integral(cube) - 56) <= 1e-12);
            for (auto& p : cube.samples) {
                const double x = 2 * p.position[0], y = 2 * p.position[1];
                const double sign = (x < 0 ? px : 1) * (y < 0 ? py : 1);
                for (auto v : {p.E, p.J, p.u, p.q}) CHECK(v == Vec{x * sign, 2 * y * sign, 3 * sign});
                for (auto v : {p.H, p.B}) CHECK(v == Vec{y * sign, 2 * x * sign, 3 * x * y * sign});
            }
        }
    }
    s.position = {.5, 0, 0};
    g = {source({{s}}), Node{revolve, {0}}, Node{cutplane, {1}}};
    g[1].copies = 4;
    const std::array<Vec, 4> expected{{{1, 2, 3}, {-2, 1, 3}, {-1, -2, 3}, {2, -1, 3}}};
    for (int sign : {-1, 1}) {
        g[1].parity = sign;
        auto cylinder = evaluate(g, 1);
        REQUIRE(cylinder.samples.size() == 4);
        CHECK(std::abs(integral(cylinder) - 14 * pi) <= 1e-12);
        for (std::size_t i = 0; i < 4; ++i) {
            auto v = expected[i];
            if (i % 2) for (auto& x : v) x *= sign;
            auto& p = cylinder.samples[i];
            for (auto a : {p.E, p.J, p.u, p.q, p.H, p.B}) CHECK(a == v);
        }
        CHECK(evaluate(g, 2).samples.size() == 2);
    }
    g[1].parity = -1;
    g[1].copies = 3;
    CHECK_THROWS_AS(evaluate(g, 1), Invalid);
}

TEST_CASE("Reject fixed samples, coincident copies, lost pitch and cycles", "[dataset]") {
    Sample a{{0, 0, 0}}, b{{1, 0, 0}};
    std::vector<Node> g{source({{a, b}}), Node{mirror, {0}}, Node{periodic_array, {0}}};
    CHECK_THROWS_AS(evaluate(g, 1), Invalid);
    g[2].origin[0] = 1;
    g[2].copies = 3;
    CHECK_THROWS_AS(evaluate(g, 2), Invalid);
    g[0].source.samples[0].domain = 2;
    CHECK(evaluate(g, 2).samples.size() == 6);
    g[0].source.samples = {Sample{{1e25, 0, 0}}};
    CHECK_THROWS_AS(evaluate(g, 2), Invalid);
    g[1].inputs = {2};
    g[2].inputs = {1};
    CHECK_THROWS_AS(evaluate(g, 0), Invalid);
    g[2].inputs = {0};
    g[2].origin[0] = -1e25;
    CHECK_THROWS_AS(evaluate(g, 1), Invalid);
    g[2].copies = std::numeric_limits<std::size_t>::max();
    CHECK_THROWS_AS(evaluate(g, 2), Invalid);
}

TEST_CASE("Saved cell fields keep both normal traces through cuts and a difference", "[dataset]") {
    kr::EmFieldDump dump;
    auto& r = dump.record;
    r.hz = 1e9;
    constexpr std::array ids{7U, 9U};
    for (int i = 0; i < 2; ++i) {
        auto& c = r.cells.emplace_back();
        c.calibrated = true;
        c.epsilon = i ? 5 : 2;
        c.geometry_m = {{i - 1., 0, 0}, {double(i), 1, 1}};
        c.fields.resize(8);
        for (auto& f : c.fields) {
            f.e[0] = {6 / c.epsilon, -2};
            f.h[1] = {3, 4};
            f.j[2] = {5, 6};
        }
    }
    const std::array probes{Probe{0, {1, .5, .5}, 1}, Probe{1, {0, .5, .5}, 1}};
    auto trace = from_em(r, ids, Part::real, probes);
    auto baseline = trace;
    std::reverse(baseline.samples.begin(), baseline.samples.end());
    for (auto& s : baseline.samples) s.E = {};
    std::vector<Node> g{source(trace), source(baseline), Node{difference_join, {0, 1}},
                        Node{cutplane, {2}}, Node{cutline, {2}, {}, 2, {0, .5, 0}},
                        Node{cutpoint, {2}, {}, 0, {0, .5, .5}}};
    for (auto cut : {3, 4, 5}) {
        auto result = evaluate(g, cut);
        REQUIRE(result.samples.size() == 2);
        const auto& a = result.samples[0];
        const auto& b = result.samples[1];
        CHECK(a.domain == 7);
        CHECK(b.domain == 9);
        CHECK(a.E[0] == 3);
        CHECK(b.E[0] == 1.2);
        CHECK(a.E[0] / b.E[0] == r.cells[1].epsilon / r.cells[0].epsilon);
    }
    auto volume = from_em(r, ids, Part::imaginary);
    CHECK(volume.samples[1].position == Vec{.5, .5, .5});
    CHECK(volume.samples[0].E[0] == -2);
    CHECK(volume.samples[0].H[1] == 4);
    CHECK(volume.samples[0].J[2] == 6);
    r.has_j = false;
    g[1].source = from_em(r, ids, Part::real, probes);
    CHECK_THROWS_AS(evaluate(g, 2), Invalid);
    r.cells[0].absorbing = true;
    CHECK_THROWS_AS(from_em(r, ids, Part::real), Invalid);
    r.cells[0].absorbing = false;
    r.cells[0].geometry_m = {{}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    r.cells[0].fields.resize(4);
    CHECK(from_em(r, ids, Part::real).samples[0].weight == 1. / 6);
}

TEST_CASE("Yee interpolation stays inside the cell and hot cells use kelvin", "[dataset]") {
    kr::FieldMesh mesh;
    mesh.pass = true;
    mesh.x = {0, 1e6, 2e6};
    mesh.y = mesh.z = {0, 1e6};
    kr::FdtdResult r;
    r.complete = true;
    for (int i = 0; i < 12; ++i) r.fields.push_back({double(i % 3 + 1), 2, 3, 4, 5, 6});
    const std::array ids{1U, 2U};
    auto d = from_fdtd(mesh, r, ids);
    REQUIRE(d.samples.size() == 2);
    CHECK(d.samples[0].E == Vec{1, -2, -3});
    CHECK(d.samples[1].E == Vec{2, -2, -3});
    CHECK(d.samples[0].H == Vec{4, -5, -6});
    CHECK(d.samples[1].position == Vec{1.5, -.5, -.5});
    CHECK(d.samples[1].weight == 1);
    r.fields.pop_back();
    CHECK_THROWS_AS(from_fdtd(mesh, r, ids), Invalid);
    kr::RfHeatResult hot;
    hot.status = kr::RfHeatStatus::OneWay;
    hot.hot = {{{}, 20, 1, 1, 0}, {{1, 0, 0}, 25, 1, 1, 0}};
    CHECK(from_rf_heat(hot, ids, std::array{1., 2.}).samples[1].scalar == 298.15);
    hot.status = kr::RfHeatStatus::Unresolved;
    CHECK_THROWS_AS(from_rf_heat(hot, ids, std::array{1., 2.}), Invalid);
}

TEST_CASE("Thermal flux is element-local and meridian weights exclude the radial factor", "[dataset]") {
    kr::thermal_nl::Mesh m;
    m.geometry = kr::thermal_nl::Geometry::Solid;
    m.nodes = {{{0, 0, 0}, 300}, {{1, 0, 0}, 302}, {{0, 1, 0}, 303}, {{0, 0, 1}, 304}};
    m.elements = {{{0, 1, 2, 3}, 2, 0, 0, 1}};
    const std::array ids{8U};
    auto t = steady(m, {300, 300, 300, 300}, {0, 0, 0, 0});
    auto d = from_thermal(m, t, ids);
    CHECK(d.samples.at(0).q == Vec{-4, -6, -8});
    CHECK(d.samples[0].weight == 1. / 6);
    CHECK(d.samples[0].scalar == 302.25);
    m.geometry = kr::thermal_nl::Geometry::Axisymmetric;
    m.nodes.pop_back();
    t = steady(m, {300, 300, 300}, {0, 0, 0});
    d = from_thermal(m, t, ids);
    CHECK(d.samples[0].q == Vec{-4, 0, -6});
    CHECK(d.samples[0].weight == .5);
    CHECK(d.extent->high == Vec{1, 0, 1});
    m.geometry = kr::thermal_nl::Geometry::Plane;
    m.thickness_m = .01;
    CHECK(from_thermal(m, t, ids).extent->low[2] == -.005);
    t.state = kr::thermal_nl::State::Invalid;
    CHECK_THROWS_AS(from_thermal(m, t, ids), Invalid);
}

TEST_CASE("Shared simplex quadrature converts displacements and local concentrations", "[dataset]") {
    kr::fem::Mesh m;
    m.mode = kr::fem::Mode::axisymmetric;
    m.points = {{1, 0, 0}, {2, 0, 0}, {1, 1, 0}};
    m.cells = {{{0, 1, 2}, 4}};
    kr::fem::State s;
    s.displacement.assign(3, {1, 2, 0});
    for (auto& q : kr::fem::detail::quadrature(m, m.cells[0]))
        s.samples.push_back({q.x, {}, {}, q.dv, 0});
    auto d = from_mechanics(m, s);
    REQUIRE(d.samples.size() == 3);
    CHECK(d.samples[0].domain == 4);
    CHECK(std::abs(d.samples[0].u[2] - .002) < 1e-17);
    CHECK(std::abs(d.samples[0].weight - 1e-6 / 6) < 1e-20);
    s.samples.pop_back();
    CHECK_THROWS_AS(from_mechanics(m, s), Invalid);
    kr::fem::Uptake u;
    u.concentration.assign(3, 2e-9);
    CHECK(std::abs(from_moisture(m, u).samples[0].scalar - 2) < 1e-14);
    m.mode = kr::fem::Mode::plane_strain;
    CHECK(from_moisture(m, u).extent->high[2] == .0005);
    u.concentration.clear();
    CHECK_THROWS_AS(from_moisture(m, u), Invalid);
}

TEST_CASE("Magnetic cell averages rotate as axial fields", "[dataset]") {
    kr::mqs::Mesh m;
    m.axisymmetric = true;
    m.x_m = {0, 1};
    m.y_m = {-1, 1};
    m.cells.resize(1);
    kr::mqs::Report r;
    r.status = kr::mqs::Status::Solved;
    r.field = {{{1, -2}, {3, -4}}};
    std::vector<Node> g{source(from_mqs(m, r, Part::imaginary)), Node{revolve, {0}}};
    g[1].copies = 4;
    auto d = evaluate(g, 1);
    CHECK(d.samples.at(1).B == Vec{0, -2, -4});
    CHECK(d.samples[0].weight == pi / 2);
    m.axisymmetric = false;
    m.depth_m = 3;
    auto plane = from_mqs(m, r, Part::real);
    CHECK(plane.samples[0].B == Vec{1, 3, 0});
    CHECK(plane.samples[0].weight == 6);
    CHECK(plane.extent->high[2] == 1.5);
    m.x_m.back() = 0;
    CHECK_THROWS_AS(from_mqs(m, r, Part::real), Invalid);
}

TEST_CASE("The volume budget applies before a solver exports a step", "[dataset]") {
    constexpr std::size_t mib = 1U << 20;
    const auto width = mib / sizeof(Sample) / 5;
    Sweep a(64, width, 1, {11, 51}, 8), b(64, width, 1, {51, 11}, 8);
    CHECK_THROWS_AS(a.append({}, {}), Invalid);
    for (std::size_t i = 0; i < 64; ++i) {
        const double x = static_cast<double>(i);
        const bool selected = i == 0 || i == 8 || i == 11 || i == 51 || i == 63;
        std::vector<Sample> payload;
        if (selected) payload.resize(width);
        for (auto sweep : {&a, &b}) {
            CHECK(sweep->wants_fields() == selected);
            const auto cursor = sweep->events().size();
            sweep->residual(1);
            sweep->residual(.125);
            CHECK(sweep->events(cursor).size() == 2);
            sweep->append({x, {x * x}, {{x, -x}}}, payload);
            auto events = sweep->events(cursor);
            REQUIRE(events.size() == 3);
            CHECK(events[1] == PlotEvent{PlotEvent::Kind::residual, i, 1, .125});
            CHECK(events[2] == PlotEvent{PlotEvent::Kind::step, i, 2, 0, x, selected});
            std::size_t bytes = 0;
            for (auto& entry : sweep->volumes()) bytes += entry.second.capacity() * sizeof(Sample);
            CHECK(bytes == sweep->field_bytes());
            CHECK(bytes <= mib);
        }
    }
    CHECK(std::ranges::equal(a.events(), b.events()));
    REQUIRE(a.points().size() == 64);
    for (std::size_t i = 0; i < 64; ++i) {
        const double x = static_cast<double>(i);
        CHECK(a.points()[i].scalars.at(0) == x * x);
        CHECK(a.points()[i].s_parameters.at(0) == std::complex<double>{x, -x});
    }
    Sweep small(2, mib, 1, {0, 1}, 1);
    CHECK_FALSE(small.wants_fields());
    small.append({}, {});
    CHECK(small.field_bytes() == 0);
    CHECK_THROWS_AS(Sweep(1, 1, std::numeric_limits<std::size_t>::max(), {}, 1), Invalid);
}

TEST_CASE("MAC follows cylindrical TM020 and TE011 through a length sweep", "[dataset]") {
    // At a fixed radius in the midplane, TM020 has axial E and TE011 has
    // azimuthal E. The two roots are the second zero of J0 and first zero of J1.
    std::array<kr::eigenmode::Mode, 2> previous{};
    unsigned swaps = 0;
    for (int step = 0; step <= 20; ++step) {
        const double aspect = .5 + .03 * step;
        const double scale = 299792458 / (2 * pi * .01);
        std::array<kr::eigenmode::Mode, 2> modes{};
        modes[0].pole = {scale * 5.52007811028631, 1};
        modes[1].pole = {scale * std::hypot(3.83170597020751, pi / aspect), 1};
        for (int i = 0; i < 16; ++i) {
            double x = std::cos(i * pi / 8), y = std::sin(i * pi / 8);
            const std::complex<double> phase{1., double(step)};
            modes[0].slice.push_back({{5 * x, 5 * y, 0}, {0, 0, phase}, {}});
            modes[1].slice.push_back({{5 * x, 5 * y, 0}, {-y * phase, x * phase, 0}, {}});
        }
        const bool crossed = modes[1].pole.frequency_hz < modes[0].pole.frequency_hz;
        if (crossed) std::swap(modes[0], modes[1]);
        if (step) {
            auto ids = track_eigenmodes(previous, modes);
            REQUIRE(ids.size() == 2);
            if (ids[0] != std::size_t(crossed) || ids[1] != std::size_t(!crossed)) ++swaps;
            previous = {modes[ids[0]], modes[ids[1]]};
        } else {
            previous = modes;
        }
    }
    CHECK(swaps == 0);
    CHECK(previous[0].pole.frequency_hz > previous[1].pole.frequency_hz);
    auto bad = previous;
    bad[0].slice[0].xyz_mm[0] += 1;
    CHECK_THROWS_AS(track_eigenmodes(previous, bad), Invalid);
    bad[0].slice.clear();
    CHECK_THROWS_AS(track_eigenmodes(previous, bad), Invalid);
}

std::string replay() {
    // Serialize values in little-endian order. Exclude object padding.
    std::string bytes;
    auto write = [&](std::uint64_t value) {
        for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<char>((value >> (8 * i)) & 255));
    };
    auto number = [&](double value) { write(std::bit_cast<std::uint64_t>(value)); };
    Sample s{{.5, 0, .5}, 3};
    s.E = s.H = s.J = s.u = s.q = s.B = {1, 2, 3};
    std::vector<Node> graph{source({{s}}), Node{revolve, {0}}, Node{mirror, {1}, {}, 2}};
    graph[1].copies = 4;
    graph[2].parity = -1;
    auto d = evaluate(graph, 2);
    Sweep sweep(64, d.samples.size(), 1, {17}, 8);
    for (int i = 0; i < 64; ++i) {
        sweep.residual(.25);
        sweep.append({double(i), {i * .5}, {{i * .25, -i * .5}}}, d.samples);
    }
    for (const auto& event : sweep.events()) {
        write(static_cast<unsigned>(event.kind));
        write(event.step);
        write(event.iteration);
        number(event.residual);
        number(event.parameter);
        write(event.retained);
    }
    for (auto& p : sweep.points()) {
        number(p.scalars[0]);
        number(p.s_parameters[0].real());
        number(p.s_parameters[0].imag());
    }
    for (auto& [step, samples] : sweep.volumes()) {
        write(step);
        for (auto& p : samples) {
            write(p.domain);
            number(p.weight);
            number(p.scalar);
            for (auto v : {p.position, p.E, p.H, p.J, p.u, p.q, p.B})
                for (double x : v) number(x);
        }
    }
    const std::array a{Mode{1, 0}, Mode{0, 1}}, b{a[1], a[0]};
    for (auto i : track_modes(a, b)) write(i);
    return bytes;
}

TEST_CASE("Field replay bytes agree on one and four workers", "[dataset][dataset-replay]") {
    auto serial = replay();
    std::vector<std::future<std::string>> workers;
    for (int i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async, replay));
    for (auto& worker : workers) CHECK((worker.get() == serial));
    CHECK(kr::input_sha256(serial) == "909be36a6b2e8a2d223369b0053865d77ef81a10247bcb929795305540d436ce");
}
} // namespace
