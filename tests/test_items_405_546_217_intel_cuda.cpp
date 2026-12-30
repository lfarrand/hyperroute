// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_spice_intel_cuda_qual.hpp"
#include "kr/input_sha256.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {
using namespace kr;
namespace q = kr::gpu::qual;
constexpr auto intel = "Intel(R) Graphics (ADL-N)";

std::string bytes(std::span<const double> values) {
    return {reinterpret_cast<const char*>(values.data()), values.size_bytes()};
}

std::string trace(const q::Voltages& volts) {
    REQUIRE(volts.size() == 2);
    REQUIRE(volts[0].size() == 4);
    REQUIRE(volts[1].size() == 4);
    return input_sha256(bytes(volts[0]) + bytes(volts[1]));
}

std::string fields(const FdtdResult& r) {
    std::string data;
    for (const auto& node : r.fields) data += bytes(node);
    return input_sha256(data);
}

TEST_CASE("Qualification requires positive evidence of FP64 execution or live refusal", "[intel_cuda]") {
    gpu::Device d{"mock", "0", {}};
    FdtdProfile p;
    p.backend = FdtdBackend::vulkan;
    p.refusals = {"mock: needs float64", "No suitable Vulkan compute device"};
    SpiceWaveforms w;
    w.refusal = SpiceRefusal::NoFloat64;
    w.diagnostic = "Vulkan shaderFloat64 is unavailable";
    REQUIRE_THROWS(q::check_field(d, p, false));
    REQUIRE_THROWS(q::check_spice(d, w));
    d.flags.float64 = gpu::Flag::No;
    REQUIRE(q::check_field(d, p, false) == q::unsupported);
    REQUIRE(q::check_spice(d, w) == q::unsupported);
    REQUIRE_THROWS(q::check_field(d, p, true));
    p.refusals = {"other: needs float64"};
    REQUIRE_THROWS(q::check_field(d, p, false));
    w.diagnostic = "Device probe does not permit FP64";
    REQUIRE_THROWS(q::check_spice(d, w));
    d.flags.float64 = gpu::Flag::Yes;
    REQUIRE_THROWS(q::check_field(d, p, false));
    REQUIRE_THROWS(q::check_spice(d, w));
    p.device = d;
    p.downloaded = 48;
    p.refusals.clear();
    REQUIRE(q::check_field(d, p, true).empty());
    p.precision = "binary32";
    REQUIRE_THROWS(q::check_field(d, p, true));
    w = {};
    w.used = SpiceBackend::Vulkan;
    w.device = d.name;
    w.direct_solves = 4;
    REQUIRE(q::check_spice(d, w).empty());
    REQUIRE_THROWS(q::ladder(d, 0));
}

TEST_CASE("Small and disabled PEX requests preserve CPU output", "[intel_cuda]") {
    PexResult p;
    p.ok = true;
    p.resistors.push_back({"", "1", "0", "", 1000});
    p.capacitors.push_back({"", "1", "0", 1e-12});
    SpiceTransient t;
    t.step_s = 1e-12;
    t.probes = {"1"};
    t.drives = {{"1", {0.001, 0}}};
    auto cpu = simulate_pex_transient(p, t);
    REQUIRE(cpu.used == SpiceBackend::Cpu);
    REQUIRE(cpu.refusal == SpiceRefusal::None);
    t.backend = SpiceBackend::Vulkan;
    auto small = simulate_pex_transient(p, t);
    REQUIRE(small.used == SpiceBackend::Cpu);
    REQUIRE(small.refusal == SpiceRefusal::Small);
    REQUIRE(small.volts == cpu.volts);
}

TEST_CASE("ADL-N capability probe excludes missing devices", "[.][intel_live]") {
    REQUIRE_THROWS(q::probe_intel("missing GPU"));
    const auto info = q::probe_intel(intel);
    REQUIRE(info.id == 0x46d1);
    REQUIRE(info.subgroup > 0);
    REQUIRE_FALSE(info.heaps.empty());
    const auto& d = info.device;
    std::cout << d.name << " driver=" << info.driver << " subgroup=" << info.subgroup
              << " shaderFloat64=" << (d.flags.float64 == gpu::Flag::Yes)
              << " shaderInt64=" << (d.flags.int64 == gpu::Flag::Yes) << " storage8=" << info.storage8
              << " range=" << d.flags.max_buffer_bytes;
    for (auto heap : info.heaps) std::cout << " heap=" << heap;
    std::cout << '\n';
}

TEST_CASE("ADL-N R+C+CC matches independent sparse LU and native replay", "[.][intel_live][intel405]") {
    const auto d = q::probe_intel(intel).device;
    for (unsigned n : {14000u, 35000u}) {
        CAPTURE(n);
        // Use engineering units and retain the Item 405 stamp order.
        // A second ordering measures roundoff independently of exact replay.
        std::ostringstream deck, alternate;
        PexResult cpu;
        cpu.ok = true;
        for (unsigned i = 1; i <= n; ++i) {
            const auto a = std::to_string(i), b = std::to_string(i - 1);
            alternate << "Ra" << i << ' ' << a << " 0 1k\nCa" << i << ' ' << a << " 0 1p\n";
            cpu.resistors.push_back({"", a, "0", "", 1000});
            cpu.capacitors.push_back({"", a, "0", 1e-12});
            if (i == 1) continue;
            alternate << "Rb" << i << ' ' << a << ' ' << b << " 800\nCb" << i << ' ' << a << ' ' << b << " 0.25p\n";
            cpu.resistors.push_back({"", a, b, "", 800});
            cpu.capacitors.push_back({"", a, b, 0.25e-12, true});
        }
        for (const auto* kind : {"R", "C"}) {
            const bool resistor = kind[0] == 'R';
            for (unsigned i = 1; i <= n; ++i) {
                deck << kind << 'a' << i << ' ' << i << (resistor ? " 0 1k\n" : " 0 1p\n");
                if (i > 1) deck << kind << 'b' << i << ' ' << i << ' ' << i - 1
                                << (resistor ? " 800\n" : " 0.25p\n");
            }
        }
        const auto drive = "I1 0 1 pulse(0 1m 0 2p 1p 1p 5p)\n.tran 1p 4p\n.probe 1 2";
        deck << drive;
        alternate << drive;
        const auto other = simulate_transient_record(alternate.str());
        REQUIRE(other.solver == "sparse-lu");
        const auto ref = simulate_transient_record(deck.str());
        REQUIRE(ref.solver == "sparse-lu");
        REQUIRE(ref.time_s.size() == 5);
        SpiceTransient t;
        t.step_s = 1e-12;
        t.drives = {{"1", {0.0005, 0.001, 0.001, 0}}};
        t.probes = {"1", "2"};
        const auto disabled = simulate_pex_transient(cpu, t);
        const auto run = q::ladder(d, n);
        const auto& selected = run.output.result;
        const auto hash = trace(selected);
        const auto native = trace(run.native.volts);
        double delta = 0, replay_delta = 0, order_delta = 0;
        q::Voltages expected;
        for (unsigned j = 0; j < 2; ++j) {
            const auto& v = ref.volts.at(t.probes[j]);
            REQUIRE(v.size() == 5);
            expected.emplace_back(v.begin() + 1, v.end());
            for (unsigned k = 0; k < 4; ++k) {
                const double diff = std::abs(v[k + 1] - other.volts.at(t.probes[j]).at(k + 1));
                REQUIRE(std::isfinite(diff));
                order_delta = std::max(order_delta, diff);
                REQUIRE(std::isfinite(selected[j][k]));
                REQUIRE(std::isfinite(run.native.volts[j][k]));
                delta = std::max(delta, std::abs(selected[j][k] - v[k + 1]));
                replay_delta = std::max(replay_delta, std::abs(run.native.volts[j][k] - v[k + 1]));
            }
        }
        CAPTURE(delta, replay_delta, order_delta);
        REQUIRE(order_delta < 1e-12);
        REQUIRE(delta < 1e-12);
        REQUIRE(replay_delta < 1e-12);
        if (d.flags.float64 == gpu::Flag::No) {
            REQUIRE(run.output.refusal == q::unsupported);
            REQUIRE(hash == trace(expected));
            REQUIRE(native == trace(disabled.volts));
        }
        std::cout << std::setprecision(17) << "pex " << n << ' ' << run.output.refusal << " LU=" << delta
                  << " reordered=" << order_delta << " native_vs_LU=" << replay_delta << " selected=" << hash << " native=" << native << '\n';
    }
}

TEST_CASE("ADL-N CPML fields and loaded port retain binary64", "[.][intel_live][intel546]") {
    const auto d = q::probe_intel(intel).device;
    const bool fallback = d.flags.float64 == gpu::Flag::No;
    FieldMesh mesh;
    mesh.pass = true;
    for (int i = 0; i < 9; ++i) {
        mesh.x.push_back(i * 100.);
        mesh.z.push_back(i * (80. + i));
        if (i < 5) mesh.y.push_back(i * 120.);
    }
    mesh.layers.push_back({"core", "test", 170, 530, 4.2, 0});
    mesh.copper.push_back({2, 2, 3, 0, true});
    FdtdRequest pulse;
    pulse.steps = pulse.step_limit = 16;
    pulse.cpml = {2, 1, 2};
    pulse.initial = {{{4, 2, 4, FdtdSite::Ez}, 1}, {{3, 1, 2, FdtdSite::Hy}, -0.002}};
    pulse.probes = {pulse.initial.front().site};
    auto empty = pulse;
    empty.initial.clear();
    const auto ref = solve_fdtd_cpu(mesh, pulse);

    FieldMesh line;
    line.pass = true;
    line.y = line.z = {0, 250};
    line.conductors = {"SIG", "GND"};
    for (std::size_t i = 0; i < 25; ++i) {
        line.x.push_back(i * 250.);
        if (i == 24) break;
        line.copper.push_back({i, 0, 0, 0, false});
        line.copper.push_back({i, 0, 1, 1, false});
    }
    FdtdPort feed{{0, 0}, {1, 1}, FdtdDirection::positive_x, 12, {0, 1}, 50, {100},
                  {64e9, 96e9, FdtdLoss::conductivity}, {64e9, 80e9, 96e9}};
    FdtdRequest sweep;
    sweep.magnetic_symmetry[1] = true;
    sweep.cpml[0] = 6;
    sweep.steps = sweep.step_limit = 800;
    const auto baseline = solve_fdtd_port(line, sweep, feed);
    for (bool split : {false, true}) {
        const auto first = q::field(d, mesh, pulse, split);
        const auto zero = q::field(d, mesh, empty, split);
        const auto next = q::field(d, mesh, pulse, split);
        REQUIRE(first.refusal == next.refusal);
        REQUIRE(first.refusal == zero.refusal);
        REQUIRE(first.result.complete);
        REQUIRE(first.result.stop == ref.stop);
        REQUIRE(first.result.fields.size() == ref.fields.size());
        REQUIRE(first.result.traces == next.result.traces);
        REQUIRE(fields(first.result) == fields(next.result));
        REQUIRE(zero.result.energy.back().joules == 0);
        REQUIRE(std::all_of(zero.result.fields.begin(), zero.result.fields.end(),
                            [](const auto& node) { return node == std::array<double, 6>{}; }));
        double peak = 0;
        for (std::size_t i = 0; i < ref.fields.size(); ++i) {
            for (int j = 0; j < 6; ++j) {
                const double delta = std::abs(ref.fields[i][j] - first.result.fields[i][j]);
                REQUIRE(std::isfinite(delta));
                peak = std::max(peak, delta);
            }
        }
        REQUIRE(peak <= 1e-12);
        const auto port = q::port(d, line, sweep, feed, split);
        REQUIRE(port.refusal == first.refusal);
        const auto parity = compare_fdtd(baseline, port.result, {}, {});
        REQUIRE(parity.accepted());
        REQUIRE(parity.valid_bins == 3);
        if (fallback) {
            REQUIRE(first.refusal == q::unsupported);
            REQUIRE(fields(first.result) == fields(ref));
            REQUIRE(first.result.traces == ref.traces);
            REQUIRE(port.result.json() == baseline.json());
        }
        std::cout << "fdtd split=" << split << ' ' << first.refusal << " field=" << peak
                  << " S11=" << parity.max_s11_error << " fields=" << fields(first.result)
                  << " port=" << input_sha256(port.result.json()) << '\n';
    }
}

TEST_CASE("ADL-N density dispatch retains verified routes on all three boards", "[.][intel_live][intel217]") {
    const auto d = q::probe_intel(intel).device;
    const std::string reuse = "tests/fixtures/reuse-target.kicad_pcb";
    REQUIRE_THROWS_AS(q::place_and_route(d, reuse, "{"), std::invalid_argument);
    std::ifstream input("out/boards/dense.floorplan.json");
    REQUIRE(input.good());
    const std::string fence{std::istreambuf_iterator<char>(input), {}};
    for (const std::string board : {"reuse-target", "ecc83-pp", "dense"}) {
        CAPTURE(board);
        const auto path = board == "reuse-target" ? reuse : "out/boards/" + board + ".kicad_pcb";
        const auto result = q::place_and_route(d, path, board == "dense" ? fence : "");
        REQUIRE_FALSE(result.pcb.empty());
        REQUIRE_FALSE(result.report.empty());
        std::cout << "placement " << board << " pcb=" << input_sha256(result.pcb)
                  << " report=" << input_sha256(result.report) << '\n';
    }
}

#ifdef KR_QUAL_NO_CUDA_DEVICE
TEST_CASE("CUDA Yee reports unavailable driver or device before launch", "[intel_cuda]") {
    REQUIRE_THROWS_AS(q::cuda_yee(0, false), std::length_error);
    try {
        auto kernel = q::cuda_yee(405, true);
        FAIL("Unexpected CUDA device on this host");
    } catch (const std::runtime_error& e) {
        const std::string message = e.what();
        std::cout << message << '\n';
        REQUIRE(message.starts_with("CUDA Yee: "));
        REQUIRE((message.find("driver") != std::string::npos || message.find("device") != std::string::npos));
    }
}
#endif
}  // namespace
