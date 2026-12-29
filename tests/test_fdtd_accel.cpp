// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_accel.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

FdtdOptions options(FdtdBackend backend) {
    FdtdOptions o;
    o.backend = backend;
#if !defined(_WIN32)
    if (const char* name = std::getenv("KR_FDTD_TEST_DEVICE")) o.device_name = name;
#endif
    return o;
}

void parity(FdtdBackend backend) {
    auto o = options(backend);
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
        CHECK(p.coefficients < p.spans);
        const auto compact = p.peak_host;
        if (backend != FdtdBackend::planes) {
            CHECK(p.peak_device > 0);
            if (backend == FdtdBackend::metal) {
                CHECK(p.device.flags.float64 == gpu::Flag::No);
                CHECK(p.device.flags.int64 == gpu::Flag::Yes);
                CHECK(p.device.flags.unified_memory == gpu::Flag::Yes);
                CHECK(p.precision == "binary64 (software)");
                CHECK(p.peak_host >= p.peak_device + 72 * ref.fields.size());
                CHECK(p.peak_device <= p.device.flags.max_buffer_bytes);
            } else CHECK(p.device.flags.float64 == gpu::Flag::Yes);
            CHECK(p.uploaded > 0);
            CHECK(p.downloaded == 48 * ref.fields.size() * ref.steps);
        }
#if defined(__SSE2__) || defined(_M_X64) || (defined(__aarch64__) && defined(__ARM_NEON))
        else {
            CHECK(p.vector_pairs > 0);
#if defined(__AVX2__)
            if (n >= 25) CHECK(p.vector_quads > 0);
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
            if (n >= 25 && __builtin_cpu_supports("avx2")) CHECK(p.vector_quads > 0);
#endif
        }
#endif
        CAPTURE(fingerprint(*first), fingerprint(ref));
        CHECK(error(*first, ref) <= 1e-12);
        REQUIRE(first->energy.size() == ref.energy.size());
        for (std::size_t j = 0; j < ref.energy.size(); ++j)
            CHECK(std::abs(first->energy[j].joules - ref.energy[j].joules) <= ref.energy[0].joules * 1e-12);
        if (backend == FdtdBackend::planes || backend == FdtdBackend::metal) {
            CHECK(first->fields == ref.fields);
            CHECK(first->traces == ref.traces);
        }
        auto other = r;
        other.initial.clear();
        auto zero = run_fdtd(mesh, other, o, p);
        REQUIRE(zero);
        CHECK(zero->energy.back().joules == 0);
        CHECK(std::all_of(zero->fields.begin(), zero->fields.end(), [](const auto& node) {
            return node == std::array<double, 6>{};
        }));
        CHECK(fingerprint(*zero) != fingerprint(*first));
        auto repeat = run_fdtd(mesh, r, o, p);
        REQUIRE(repeat);
        CHECK(first->traces == repeat->traces);
        CHECK(first->stop == repeat->stop);
        CHECK(std::memcmp(first->fields.data(), repeat->fields.data(),
                          first->fields.size() * sizeof(first->fields.front())) == 0);
        o.separate_cpml = true;
        auto split = run_fdtd(mesh, r, o, p);
        REQUIRE(split);
        CHECK(fingerprint(*first) == fingerprint(*split));
        CHECK(first->traces == split->traces);
        o.separate_cpml = false;
        o.compact_coefficients = false;
        auto expanded = run_fdtd(mesh, r, o, p);
        REQUIRE(expanded);
        CHECK(p.coefficients == p.spans);
        CHECK(p.peak_host > compact);
        CHECK(first->fields == expanded->fields);
        o.compact_coefficients = true;
        o.host_limit = compact - 1;
        CHECK_FALSE(run_fdtd(mesh, r, o, p));
        REQUIRE_FALSE(p.refusals.empty());
        CHECK(p.refusals.back() == "Host memory limit exceeded");
        o.host_limit = compact;
        REQUIRE(run_fdtd(mesh, r, o, p));
        o.host_limit = std::numeric_limits<std::uint64_t>::max();
        if (p.peak_device) {
            o.device_limit = p.peak_device - 1;
            CHECK_FALSE(run_fdtd(mesh, r, o, p));
            REQUIRE_FALSE(p.refusals.empty());
            CHECK(p.refusals.back() == "Device memory limit exceeded");
            ++o.device_limit;
            CHECK(run_fdtd(mesh, r, o, p));
            o.device_limit = std::numeric_limits<std::uint64_t>::max();
        }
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
    auto o = options(backend);
    const auto run = run_fdtd_port(m, r, port, o, p);
    CAPTURE(p.refusals);
    REQUIRE(run);
    auto other = port;
    other.load.ohms = 75;
    const auto changed = run_fdtd_port(m, r, other, o, p);
    REQUIRE(changed);
    CHECK(changed->bins.front().voltage != run->bins.front().voltage);
    const auto repeat = run_fdtd_port(m, r, port, o, p);
    REQUIRE(repeat);
    REQUIRE(repeat->bins.size() == run->bins.size());
    CHECK(repeat->peak_j == run->peak_j);
    CHECK(repeat->residual_j == run->residual_j);
    CHECK(compare_fdtd(ref, *run, {}, {}).accepted() == expect_convergence);
    REQUIRE(run->converged == ref.converged);
    REQUIRE(run->bins.size() == ref.bins.size());
    for (std::size_t i = 0; i < ref.bins.size(); ++i) {
        const auto& a = run->bins[i];
        const auto& b = ref.bins[i];
        CHECK(a.voltage == repeat->bins[i].voltage);
        CHECK(a.current == repeat->bins[i].current);
        CHECK(a.s11 == repeat->bins[i].s11);
        CHECK(a.state == repeat->bins[i].state);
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
    for (auto b : {FdtdBackend::cuda, FdtdBackend::level_zero, FdtdBackend::metal}) {
#ifdef KR_FDTD_METAL
        if (b == FdtdBackend::metal) continue;
#endif
        o.backend = b;
        CHECK_FALSE(run_fdtd(m, r, o, p));
        CHECK(p.backend == b);
        REQUIRE(p.refusals.size() == 1);
        CHECK(p.refusals.front().find("unavailable") != std::string::npos);
    }
    for (auto b : {FdtdBackend::vulkan, FdtdBackend::hip, FdtdBackend::metal}) {
        o.backend = b;
        o.device_limit = 1;
        CHECK_FALSE(run_fdtd(m, r, o, p));
        CHECK_FALSE(p.refusals.empty());
        o.device_limit = std::numeric_limits<std::uint64_t>::max();
        o.device_name = "no such compute device";
        CHECK_FALSE(run_fdtd(m, r, o, p));
        CHECK_FALSE(p.refusals.empty());
        o.device_name.clear();
    }
    o.backend = FdtdBackend::planes;
    for (auto limit : {1, 48000}) {
        o.host_limit = limit;
        CHECK_FALSE(run_fdtd(m, r, o, p));
        REQUIRE(p.refusals.size() == 1);
        CHECK(p.refusals.front().find("Host memory") != std::string::npos);
    }
}

TEST_CASE("Field qualification rejects changed routes, verdicts and complex errors", "[fdtd_accel]") {
    FdtdReflection ref{};
    ref.converged = true;
    ref.bins.resize(2);
    const std::string route("a\0b", 3);
    const auto check = [&](const FdtdReflection& run) { return compare_fdtd(ref, run, route, route); };
    REQUIRE_FALSE(check(ref).accepted());
    ref.bins[0].state = FdtdBinState::weak;
    ref.bins[1].state = FdtdBinState::valid;
    ref.bins[1].s11 = 0.;
    auto other = ref;
    other.bins[1].s11 = std::complex<double>{0, 0.001};
    CHECK(check(other).accepted());
    CHECK(check(other).valid_bins == 1);
    CHECK_FALSE(compare_fdtd(ref, other, route, std::string("a\0c", 3)).accepted());
    other.bins[1].s11 = std::complex<double>{0.0008, 0.0008};
    CHECK_FALSE(check(other).accepted());
    other.bins[1].s11 = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(check(other).accepted());
    other.bins[1].s11 = 0.;
    other.bins[1].incident_w = std::numeric_limits<double>::infinity();
    CHECK_FALSE(check(other).accepted());
    other = ref;
    other.bins[1].s11.reset();
    CHECK_FALSE(check(other).accepted());
    other = ref;
    other.bins[0].state = FdtdBinState::power_excess;
    CHECK_FALSE(check(other).accepted());
    other = ref;
    other.converged = false;
    CHECK_FALSE(check(other).accepted());
    other = ref;
    other.bins[1].hz = 1;
    CHECK_FALSE(check(other).accepted());
    other.bins.clear();
    CHECK_FALSE(check(other).accepted());
}

TEST_CASE("Metal field and transform parity on an Apple GPU", "[.][fdtd_metal]") {
    parity(FdtdBackend::metal);
    reflection(FdtdBackend::metal, 800, true, 40);
    reflection(FdtdBackend::metal, 23, false);
}

TEST_CASE("Metal preserves long compensated sums", "[.][fdtd_metal_long]") {
    reflection(FdtdBackend::metal, 32000, true);
}

TEST_CASE("Metal matches CPU compensation across transform groups", "[.][fdtd_metal]") {
    auto port = feed();
    port.frequencies_hz.clear();
    for (int i = 0; i <= 16; ++i) port.frequencies_hz.push_back(64e9 + 2e9 * i);
    port.band.low_hz = port.frequencies_hz.front();
    port.band.high_hz = port.frequencies_hz.back();
    FdtdRequest r;
    r.steps = r.step_limit = 800;
    r.magnetic_symmetry = {true, true, false};
    FdtdProfile p;
    const auto mesh = gap();
    const auto cpu = run_fdtd_port(mesh, r, port, options(FdtdBackend::planes), p);
    REQUIRE(cpu);
    REQUIRE(cpu->converged);
    const auto gpu = run_fdtd_port(mesh, r, port, options(FdtdBackend::metal), p);
    REQUIRE(gpu);
    CHECK(gpu->json() == cpu->json());
    REQUIRE(gpu->bins.size() == cpu->bins.size());
    for (std::size_t i = 0; i < cpu->bins.size(); ++i) {
        CHECK(gpu->bins[i].s11 == cpu->bins[i].s11);
        CHECK(gpu->bins[i].current == cpu->bins[i].current);
        CHECK(gpu->bins[i].voltage == cpu->bins[i].voltage);
    }
}

TEST_CASE("Metal rejects a different device and counts shared transform storage", "[.][fdtd_metal]") {
    auto o = options(FdtdBackend::metal);
    FdtdProfile p;
    FdtdRequest r;
    r.steps = r.step_limit = 23;
    r.magnetic_symmetry = {true, true, false};
    const auto mesh = gap();
    auto port = feed();
    REQUIRE(run_fdtd_port(mesh, r, port, o, p));
    const auto host = p.peak_host, device = p.peak_device;
    o.host_limit = host;
    o.device_limit = device;
    REQUIRE(run_fdtd_port(mesh, r, port, o, p));
    --o.host_limit;
    CHECK_FALSE(run_fdtd_port(mesh, r, port, o, p));
    REQUIRE(p.refusals.size() == 1);
    CHECK(p.refusals.front() == "Host memory limit exceeded");
    ++o.host_limit;
    --o.device_limit;
    CHECK_FALSE(run_fdtd_port(mesh, r, port, o, p));
    REQUIRE(p.refusals.size() == 1);
    CHECK(p.refusals.front() == "Device memory limit exceeded");
    ++o.device_limit;
    o.device_name = "no such compute device";
    CHECK_FALSE(run_fdtd_port(mesh, r, port, o, p));
    CHECK(p.backend == FdtdBackend::metal);
    REQUIRE(p.refusals.size() == 1);
    CHECK(p.refusals.front().find("device name mismatch") != std::string::npos);
}

TEST_CASE("HIP field and transform parity on a compute device", "[.][fdtd_hip]") {
    parity(FdtdBackend::hip);
    reflection(FdtdBackend::hip, 800, true, 40);
    reflection(FdtdBackend::hip, 23, false);
}

// Emit one tab-separated row for the hardware record. This test is opt-in.
void record(FdtdBackend backend) {
    auto o = options(backend);
    FdtdProfile p;
    const auto emit = [&](std::size_t n, std::size_t steps, double delta, double energy, double s11) {
        std::printf("FDTD\t%s\t%s\t%llu\t%d\t%d\t%d\t%zu\t%zu\t%llu\t%llu\t%llu\t%llu\t%zu\t%zu\t%zu"
                    "\t%.17g\t%.17g\t%.17g\t%.9g\t%.9g\t%.9g\t%.9g\t%zu\n",
                    p.device.name, p.device.driver, static_cast<unsigned long long>(p.device.flags.max_buffer_bytes),
                    p.device.flags.unified_memory == gpu::Flag::Yes, o.separate_cpml, o.compact_coefficients, n, steps,
                    static_cast<unsigned long long>(p.peak_host), static_cast<unsigned long long>(p.peak_device),
                    static_cast<unsigned long long>(p.uploaded), static_cast<unsigned long long>(p.downloaded),
                    p.spans, p.coefficients, p.vector_quads, delta, energy, s11, p.setup_s, p.transfer_s, p.update_s,
                    p.total_s, p.vector_pairs);
        for (const auto& reason : p.refusals) std::printf("REFUSED\t%s\n", reason.c_str());
    };
    for (const auto n : {9, 25, 129}) {
        const auto mesh = fixture(n);
        const auto r = pulse();
        const auto ref = solve_fdtd_cpu(mesh, r);
        for (bool split : {false, true}) {
            for (bool compact : {true, false}) {
                o.separate_cpml = split;
                o.compact_coefficients = compact;
                const auto run = run_fdtd(mesh, r, o, p);
                CAPTURE(p.refusals);
                REQUIRE(run);
                REQUIRE(run->steps == ref.steps);
                REQUIRE(run->stop == ref.stop);
                REQUIRE(run->complete == ref.complete);
                REQUIRE(run->converged == ref.converged);
                if (backend == FdtdBackend::planes || backend == FdtdBackend::metal) {
                    REQUIRE(run->fields == ref.fields);
                    REQUIRE(run->traces == ref.traces);
                }
                REQUIRE(run->energy.size() == ref.energy.size());
                double energy = 0;
                for (std::size_t j = 0; j < ref.energy.size(); ++j)
                    energy = std::max(energy, std::abs(run->energy[j].joules - ref.energy[j].joules));
                const double delta = error(*run, ref);
                REQUIRE(delta <= 1e-12);
                REQUIRE(energy <= ref.energy.front().joules * 1e-12);
                emit(n, r.steps, delta, energy, 0);
            }
        }
    }
    auto m = gap();
    m.x.clear();
    m.copper.clear();
    for (std::size_t i = 0; i < 25; ++i) m.x.push_back(250. * i);
    for (std::size_t i = 0; i < 24; ++i) {
        m.copper.push_back({i, 0, 0, 0, false});
        m.copper.push_back({i, 0, 1, 1, false});
    }
    auto port = feed();
    port.plane = 12;
    port.band.low_hz *= 40;
    port.band.high_hz *= 40;
    for (auto& hz : port.frequencies_hz) hz *= 40;
    FdtdRequest r;
    r.magnetic_symmetry = {false, true, false};
    r.cpml[0] = 6;
    r.steps = r.step_limit = 800;
    const auto ref = solve_fdtd_port(m, r, port);
    REQUIRE(ref.converged);
    for (bool split : {false, true}) {
        for (bool compact : {true, false}) {
            o.separate_cpml = split;
            o.compact_coefficients = compact;
            const auto run = run_fdtd_port(m, r, port, o, p);
            REQUIRE(run);
            const auto comparison = compare_fdtd(ref, *run, {}, {});
            REQUIRE(comparison.accepted());
            REQUIRE(comparison.valid_bins == 3);
            double power = 0;
            for (std::size_t j = 0; j < ref.bins.size(); ++j) {
                const auto& a = ref.bins[j];
                const auto& b = run->bins[j];
                power = std::max({power, std::abs(a.incident_w - b.incident_w),
                                  std::abs(a.accepted_w - b.accepted_w)});
                REQUIRE(std::abs(a.accepted_w - b.accepted_w) <= a.incident_w * 1e-10);
                REQUIRE(std::abs(a.incident_w - b.incident_w) <= a.incident_w * 1e-10);
            }
            emit(m.x.size(), r.steps, 0, power, comparison.max_s11_error);
        }
    }
}

TEST_CASE("Record the scalar and vector field profiles", "[.][fdtd_record_cpu]") {
    record(FdtdBackend::reference);
    record(FdtdBackend::planes);
}

TEST_CASE("Record the Metal field profile", "[.][fdtd_record_metal]") {
    record(FdtdBackend::metal);
}

TEST_CASE("Record the Vulkan field profile", "[.][fdtd_record_vulkan]") {
    record(FdtdBackend::vulkan);
}

TEST_CASE("Record the HIP field profile", "[.][fdtd_record_hip]") {
    record(FdtdBackend::hip);
}

TEST_CASE("Vulkan field and transform parity on a compute device", "[.][fdtd_vulkan]") {
    parity(FdtdBackend::vulkan);
    // A wider band fits a complete pulse and decay interval in 800 steps.
    reflection(FdtdBackend::vulkan, 800, true, 40);
    reflection(FdtdBackend::vulkan, 23, false);
}
}  // namespace
