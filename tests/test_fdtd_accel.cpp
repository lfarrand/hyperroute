// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_accel.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

namespace {
using namespace kr;

FieldMesh fixture(std::size_t n) {
    FieldMesh m;
    m.pass = true;
    for (std::size_t i = 0; i < n; ++i) m.x.push_back(i * 100.);
    for (std::size_t i = 0; i < n / 2 + 1; ++i) m.y.push_back(i * 120.);
    for (std::size_t i = 0; i < 9; ++i) m.z.push_back(i * (80. + i));
    m.layers.push_back({"core", "test", 170, 530, 4.2, 0});
    m.copper.push_back({2, 2, 3, 0, true});
    if (n == 25)
        for (std::size_t x = 3; x + 1 < n; x += 2)
            for (std::size_t y = 1; y + 1 < m.y.size(); ++y)
                m.copper.push_back({x, y, 5, 0, y % 3 == 0});
    return m;
}

FdtdRequest pulse() {
    FdtdRequest r;
    r.steps = r.step_limit = 16;
    r.cpml = {2, 1, 2};
    r.initial = {{{4, 2, 4, FdtdSite::Ez}, 1.0}, {{3, 1, 2, FdtdSite::Hy}, -0.002}};
    r.probes = {r.initial[0].site, r.initial[1].site, {1, 1, 1, FdtdSite::Hx}};
    return r;
}

// FNV-1a in node, component and least-significant-byte order.
std::uint64_t fingerprint(const FdtdResult& result) {
    std::uint64_t h = 14695981039346656037ULL;
    for (const auto& node : result.fields)
        for (double value : node) {
            auto bits = std::bit_cast<std::uint64_t>(value);
            for (int i = 0; i < 8; ++i, bits >>= 8) h = (h ^ (bits & 255)) * 1099511628211ULL;
        }
    return h;
}

double error(const FdtdResult& a, const FdtdResult& b) {
    double worst = 0;
    for (std::size_t i = 0; i < a.fields.size(); ++i)
        for (int j = 0; j < 6; ++j) {
            const double delta = std::abs(a.fields[i][j] - b.fields.at(i)[j]);
            if (!std::isfinite(delta)) throw std::runtime_error("Non-finite field error");
            worst = std::max(worst, delta);
        }
    return worst;
}

FieldMesh gap() {
    FieldMesh m;
    m.pass = true;
    m.x = m.y = m.z = {0, 250};
    m.conductors = {"SIG", "GND"};
    m.copper = {{0, 0, 0, 0, false}, {0, 0, 1, 1, false}};
    return m;
}

FdtdPort feed() {
    return {{0, 0}, {1, 1}, FdtdDirection::positive_x, 0, {0, 1}, 50, {100},
            {1.6e9, 2.4e9, FdtdLoss::conductivity}, {1.6e9, 2e9, 2.4e9}};
}

void parity(FdtdBackend backend) {
    FdtdOptions o;
    o.backend = backend;
    FdtdProfile p;
    for (std::size_t n : {9, 25, 65}) {
        const auto mesh = fixture(n);
        const auto r = pulse();
        const auto ref = solve_fdtd_cpu(mesh, r);
        o.separate_cpml = false;
        const auto first = run_fdtd(mesh, r, o, p);
        CAPTURE(n, p.refusals);
        REQUIRE(first);
        REQUIRE(first->steps == ref.steps);
        CHECK(first->stop == ref.stop);
        CHECK(first->complete == ref.complete);
        CHECK(p.spans > 0);
        CHECK(p.peak_host > ref.fields.size() * sizeof(ref.fields.front()));
        if (backend == FdtdBackend::vulkan) {
            CHECK(p.peak_device > 0);
            CHECK(p.device.flags.float64 == gpu::Flag::Yes);
            CHECK(p.uploaded > 0);
            CHECK(p.downloaded == 48 * ref.fields.size() * ref.steps);
        }
#if defined(__SSE2__) || defined(_M_X64)
        else CHECK(p.vector_pairs > 0);
#endif
        CAPTURE(fingerprint(*first), fingerprint(ref));
        CHECK(error(*first, ref) <= 1e-12);
        REQUIRE(first->energy.size() == ref.energy.size());
        for (std::size_t j = 0; j < ref.energy.size(); ++j)
            CHECK(std::abs(first->energy[j].joules - ref.energy[j].joules) <= ref.energy[0].joules * 1e-12);
        if (backend == FdtdBackend::planes) {
            CHECK(first->fields == ref.fields);
            CHECK(first->traces == ref.traces);
        }
        auto other = r;
        other.initial.clear();
        auto zero = run_fdtd(mesh, other, o, p);
        REQUIRE(zero);
        CHECK(zero->energy.back().joules == 0);
        CHECK(fingerprint(*zero) != fingerprint(*first));
        auto repeat = run_fdtd(mesh, r, o, p);
        REQUIRE(repeat);
        CHECK(std::memcmp(first->fields.data(), repeat->fields.data(),
                          first->fields.size() * sizeof(first->fields.front())) == 0);
        o.separate_cpml = true;
        auto split = run_fdtd(mesh, r, o, p);
        REQUIRE(split);
        CHECK(fingerprint(*first) == fingerprint(*split));
        CHECK(first->traces == split->traces);
    }
}

void reflection(FdtdBackend backend, std::size_t steps, bool expect_convergence, double frequency_scale = 1) {
    FdtdRequest r;
    r.steps = r.step_limit = steps;
    r.magnetic_symmetry = {true, true, false};
    const auto m = gap();
    auto port = feed();
    port.band.low_hz *= frequency_scale;
    port.band.high_hz *= frequency_scale;
    for (auto& hz : port.frequencies_hz) hz *= frequency_scale;
    const auto ref = solve_fdtd_port(m, r, port);
    REQUIRE(ref.converged == expect_convergence);
    FdtdProfile p;
    FdtdOptions o;
    o.backend = backend;
    const auto run = run_fdtd_port(m, r, port, o, p);
    REQUIRE(run);
    REQUIRE(run->converged == ref.converged);
    REQUIRE(run->bins.size() == ref.bins.size());
    for (std::size_t i = 0; i < ref.bins.size(); ++i) {
        const auto& a = run->bins[i];
        const auto& b = ref.bins[i];
        REQUIRE(a.state == b.state);
        CHECK(std::abs(a.voltage - b.voltage) < 1e-12);
        CHECK(std::abs(a.current - b.current) < 1e-12);
        if (ref.converged) {
            REQUIRE(a.s11);
            REQUIRE(b.s11);
            CHECK(std::abs(*a.s11 - *b.s11) <= 0.001);
            CHECK(std::abs(a.incident_w - b.incident_w) < b.incident_w * 1e-10);
            CHECK(std::abs(a.accepted_w - b.accepted_w) < b.incident_w * 1e-10);
        } else CHECK_FALSE(a.s11);
    }
}

TEST_CASE("Vector planes preserve graded Yee fields and CPML across runs", "[fdtd_accel]") {
    parity(FdtdBackend::planes);
}

TEST_CASE("Compensated voltage and current sums preserve valid and truncated bins", "[fdtd_accel]") {
    reflection(FdtdBackend::planes, 32000, true);
    reflection(FdtdBackend::planes, 23, false);
}

TEST_CASE("Reference selection, symmetry, odd tails and physical stops", "[fdtd_accel]") {
    auto m = fixture(9);
    auto r = pulse();
    r.cpml = {};
    r.magnetic_symmetry = {true, true, true};
    r.step_limit = 7;
    FdtdProfile p;
    FdtdOptions o;
    const auto ref = run_fdtd(m, r, o, p);
    REQUIRE(ref);
    CHECK(p.spans == 0);
    o.backend = FdtdBackend::planes;
    auto a = run_fdtd(m, r, o, p);
    REQUIRE(a);
    CHECK(a->stop == FdtdStop::step_limit);
    CHECK(a->fields == ref->fields);
    r.energy_limit_j = 1e-40;
    a = run_fdtd(m, r, o, p);
    REQUIRE(a);
    CHECK(a->stop == FdtdStop::energy_limit);
    CHECK(a->steps == 0);
    r.dt = 1;
    CHECK_THROWS_AS(run_fdtd(m, r, o, p), std::invalid_argument);
}

TEST_CASE("Refusals retain the requested engine and never fall back silently", "[fdtd_accel]") {
    const auto m = fixture(9);
    const auto r = pulse();
    FdtdProfile p;
    FdtdOptions o;
    for (auto b : {FdtdBackend::hip, FdtdBackend::metal, FdtdBackend::cuda, FdtdBackend::level_zero}) {
        o.backend = b;
        CHECK_FALSE(run_fdtd(m, r, o, p));
        CHECK(p.backend == b);
        REQUIRE(p.refusals.size() == 1);
        CHECK(p.refusals.front().find("unavailable") != std::string::npos);
    }
    o.backend = FdtdBackend::vulkan;
    o.device_limit = 1;
    CHECK_FALSE(run_fdtd(m, r, o, p));
    CHECK_FALSE(p.refusals.empty());
    o.device_name = "no such compute device";
    CHECK_FALSE(run_fdtd(m, r, o, p));
    CHECK_FALSE(p.refusals.empty());
    o.backend = FdtdBackend::planes;
    for (auto limit : {1, 48000}) {
        o.host_limit = limit;
        CHECK_FALSE(run_fdtd(m, r, o, p));
        REQUIRE(p.refusals.size() == 1);
        CHECK(p.refusals.front().find("Host memory") != std::string::npos);
    }
}

TEST_CASE("Vulkan field and transform parity on a compute device", "[.][fdtd_vulkan]") {
    parity(FdtdBackend::vulkan);
    // A wider band fits a complete pulse and decay interval in 800 steps.
    reflection(FdtdBackend::vulkan, 800, true, 40);
    reflection(FdtdBackend::vulkan, 23, false);
}
}  // namespace
