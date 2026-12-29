// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/pex_extract.hpp"
#include "kr/spice_gpu.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {
using namespace kr;

bool requested(const char* name) {
#ifdef _WIN32
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, name) == 0 && n > 1;
#else
    return std::getenv(name) != nullptr;
#endif
}

PexResult ladder(int n) {
    PexResult p;
    p.ok = true;
    for (int i = 1; i <= n; ++i) {
        auto a = std::to_string(i), b = std::to_string(i - 1);
        p.resistors.push_back({"", a, "0", "", 1000});
        p.capacitors.push_back({"", a, "0", 1e-12});
        if (i > 1) {
            p.resistors.push_back({"", a, b, "", 800});
            p.capacitors.push_back({"", a, b, 0.25e-12, true});
        }
    }
    return p;
}

SpiceTransient ramp() {
    SpiceTransient t;
    t.step_s = 1e-12;
    t.drives = {{"1", {0.0005, 0.001, 0.001, 0}}};
    t.probes = {"1", "2"};
#ifdef _WIN32
    char device[256] = {};
    std::size_t n = 0;
    REQUIRE(getenv_s(&n, device, sizeof(device), "KR_SPICE_DEVICE") == 0);
    t.vulkan_device = device;
#else
    if (const auto* device = std::getenv("KR_SPICE_DEVICE")) t.vulkan_device = device;
#endif
    return t;
}

void compare_deck(const PexResult& p, const SpiceTransient& t, const SpiceWaveforms& wave, bool external,
                  bool sparse = false) {
    std::ostringstream deck;
    deck.precision(17);
    int id = 0;
    auto add = [&](char kind, const auto& part, double value) {
        deck << kind << ++id << ' ' << part.node_a << ' ' << part.node_b << ' ' << value << '\n';
    };
    for (const auto& r : p.resistors) add('R', r, r.r_ohm);
    for (const auto& c : p.capacitors) add('C', c, c.c_f);
    for (const auto& l : p.inductors) add('L', l, l.l_h);
    deck << "I1 0 " << t.drives.front().node << " pulse(0 1m 0 2p 1p 1p 5p)\n.tran 1p 4p\n.probe";
    for (const auto& name : t.probes) deck << ' ' << name;
    SpiceOptions options;
    if (external) options.engine = "ngspice";
    const auto ref = simulate_spice(deck.str(), options);
    REQUIRE(ref.passed);
    if (external)
        REQUIRE(ref.json.find("\"solver\":\"klu\"") != std::string::npos);
    else if (sparse)
        REQUIRE(ref.json.find("\"solver\":\"sparse-lu\"") != std::string::npos);
    REQUIRE(ref.axis.size() >= 2);
    for (std::size_t j = 0; j < wave.volts.size(); ++j) {
        const auto& v = ref.probes.at(j).samples;
        double sum = 0, peak = 0;
        for (std::size_t i = 0; i < wave.volts[j].size(); ++i) {
            // ngspice uses adaptive steps. Interpolate onto the fixed observation grid.
            const double time = (i + 1) * t.step_s;
            auto it = std::lower_bound(ref.axis.begin() + 1, ref.axis.end(), time);
            if (it == ref.axis.end()) --it;
            const auto k = it - ref.axis.begin();
            const double alpha = (time - ref.axis[k - 1]) / (ref.axis[k] - ref.axis[k - 1]);
            const double expected = std::lerp(v[k - 1].real(), v[k].real(), alpha);
            const double error = std::abs(wave.volts[j][i] - expected);
            REQUIRE(std::isfinite(error));
            sum += error * error;
            peak = std::max(peak, error);
        }
        const double rms = std::sqrt(sum / wave.volts[j].size());
        if (requested("KR_SPICE_REPORT"))
            std::cout << std::setprecision(17) << "reference " << options.engine << ' ' << p.resistors.size()
                      << ' ' << j << ' ' << rms << ' ' << peak << '\n';
        CAPTURE(j, rms, peak);
        CHECK(rms <= (external ? 0.001 : 1e-12));
        CHECK(peak <= (external ? 0.005 : 1e-12));
    }
}

bool active(const SpiceWaveforms& r) {
    INFO(r.diagnostic);
    if (r.used == SpiceBackend::Vulkan) {
        REQUIRE(r.refusal == SpiceRefusal::None);
        REQUIRE_FALSE(r.device.empty());
        if (requested("KR_SPICE_REPORT"))
            std::cout << "device " << r.device << " direct " << r.direct_solves << " pcg " << r.pcg_solves
                      << " factors " << r.vulkan_factorizations << " peak " << std::setprecision(17)
                      << r.peak_v << " rms " << r.rms_v << '\n';
        return true;
    }
    REQUIRE_FALSE(requested("KR_REQUIRE_SPICE_VULKAN"));
    REQUIRE_FALSE(r.diagnostic.empty());
    REQUIRE((r.refusal == SpiceRefusal::NotBuilt || r.refusal == SpiceRefusal::NoDevice ||
             r.refusal == SpiceRefusal::NoFloat64 || r.refusal == SpiceRefusal::Memory));
    return false;
}

TEST_CASE("spice GPU small circuits stay on CPU and agree with native MNA", "[spice_gpu]") {
    auto p = ladder(64);
    auto t = ramp();
    t.backend = SpiceBackend::Vulkan;
    t.min_nodes = 0;
    auto r = simulate_pex_transient(p, t);
    REQUIRE(r.used == SpiceBackend::Cpu);
    CHECK(r.refusal == SpiceRefusal::Small);
    CHECK(r.max_charge_error_c > 0);
    compare_deck(p, t, r, false);
    if (requested("KR_TEST_NGSPICE")) compare_deck(p, t, r, true);
    p.inductors.push_back({"", "2", "3", "", 1e-8});
    compare_deck(p, t, simulate_pex_transient(p, t), false);
}

TEST_CASE("spice GPU extracted board uses the RLC endpoint names", "[spice_gpu]") {
    auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (general (thickness 1.54))
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 1 "A")
      (footprint "T:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
        (pad "2" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "A")))
      (footprint "T:R" (layer "F.Cu") (at 20 10) (property "Reference" "R2")
        (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "A")))
      (segment (start 10 10) (end 20 10) (width 0.2) (layer "F.Cu") (net 1))))");
    auto p = extract_pex(pcb);
    REQUIRE(p.ok);
    REQUIRE(p.ports.size() == 2);
    REQUIRE_FALSE(p.inductors.empty());
    auto t = ramp();
    t.probes = {p.ports[0].port_name, p.ports[1].port_name};
    t.drives[0].node = t.probes[0];
    for (auto& node : t.probes) p.resistors.push_back({"", node, "0", "", 1});
    t.backend = SpiceBackend::Vulkan;
    auto result = simulate_pex_transient(p, t);
    REQUIRE(result.refusal == SpiceRefusal::Small);
    compare_deck(p, t, result, false);
    if (requested("KR_TEST_NGSPICE")) compare_deck(p, t, result, true);
}

TEST_CASE("spice GPU preflight returns the complete CPU waveform", "[spice_gpu]") {
    auto p = ladder(5000);
    auto t = ramp();
    auto baseline = simulate_pex_transient(p, t);
    t.backend = SpiceBackend::Vulkan;
    t.min_nodes = 5001;
    const auto small = simulate_pex_transient(p, t);
    CHECK(small.refusal == SpiceRefusal::Small);
    CHECK(small.volts == baseline.volts);
    t.min_nodes = 5000;
    const auto device = t.vulkan_device;
    t.vulkan_device = "missing-405-device";
    const auto missing = simulate_pex_transient(p, t);
    CHECK((missing.refusal == SpiceRefusal::NoDevice || missing.refusal == SpiceRefusal::NotBuilt));
    CHECK(missing.volts == baseline.volts);
    t.vulkan_device = device;
    t.device_limits.emplace();
    for (auto flag : {gpu::Flag::No, gpu::Flag::Unknown, gpu::Flag::Yes}) {
        t.device_limits->float64 = flag;
        auto r = simulate_pex_transient(p, t);
        CHECK(r.used == SpiceBackend::Cpu);
        CHECK(r.refusal == (flag == gpu::Flag::Yes ? SpiceRefusal::Memory : SpiceRefusal::NoFloat64));
        CHECK(r.volts == baseline.volts);
    }
    t.device_limits.reset();
    t.backend = SpiceBackend::Cudss;
    auto optional = simulate_pex_transient(p, t);
    if (optional.used == SpiceBackend::Cpu) {
        CHECK((optional.refusal == SpiceRefusal::NotBuilt || optional.refusal == SpiceRefusal::NoDevice ||
               optional.refusal == SpiceRefusal::Memory));
        if (optional.refusal == SpiceRefusal::NotBuilt)
            CHECK(optional.diagnostic.find("cuDSS unavailable") != std::string::npos);
        CHECK_FALSE(optional.diagnostic.empty());
        CHECK(optional.volts == baseline.volts);
    } else
        CHECK(optional.peak_v <= 0.005);
}

TEST_CASE("spice GPU exact PEX ladders repeat and recover from a stalled PCG", "[spice_gpu]") {
    for (int n : {14000, 35000}) {
        auto p = ladder(n);
        auto t = ramp();
        const auto cpu = simulate_pex_transient(p, t);
        t.backend = SpiceBackend::Vulkan;
        for (unsigned iterations : {0, 1, 32}) {
            CAPTURE(n, iterations);
            t.pcg_iterations = iterations;
            auto r = simulate_pex_transient(p, t);
            REQUIRE(r.volts.size() == 2);
            REQUIRE(r.volts[0].size() == 4);
            CHECK(r.volts[0][2] > 0.001);
            CHECK(r.volts[1][2] > 0);
            if (active(r)) {
                CHECK(r.rms_v < 1e-12);
                CHECK(r.peak_v < 1e-12);
                CHECK(r.direct_solves == (iterations == 32 ? 0 : 4));
                CHECK(r.pcg_solves == (iterations == 32 ? 4 : 0));
                CHECK(r.vulkan_factorizations == (iterations == 32 ? 0 : 1));
                CHECK(r.max_charge_error_c == Catch::Approx(cpu.max_charge_error_c));
                auto again = simulate_pex_transient(p, t);
                REQUIRE(again.used == r.used);
                CHECK(again.volts == r.volts);
            } else
                CHECK(r.volts == cpu.volts);
            if (!iterations) {
                compare_deck(p, t, r, false, true);
                if (requested("KR_TEST_NGSPICE")) compare_deck(p, t, r, true);
            }
        }
    }
}

TEST_CASE("spice GPU rejects a numerically singular pivot and returns the full CPU trace", "[spice_gpu]") {
    auto p = ladder(5000);
    // The undriven pair has a positive return path. Its second pivot is
    // about five ulps of the original diagonal. CPU replay is still valid.
    p.resistors.push_back({"", "a", "b", "", 1});
    p.resistors.push_back({"", "a", "0", "", 1e15});
    auto t = ramp();
    t.pcg_iterations = 0;
    const auto cpu = simulate_pex_transient(p, t);
    t.backend = SpiceBackend::Vulkan;
    const auto r = simulate_pex_transient(p, t);
    REQUIRE(r.used == SpiceBackend::Cpu);
    CHECK(r.volts == cpu.volts);
    if (r.refusal == SpiceRefusal::Solver) {
        CHECK(r.diagnostic.find("pivot") != std::string::npos);
    } else {
        CHECK_FALSE(active(r));
    }
}

TEST_CASE("spice GPU Chord Newton checks the linearized KCL and refactors", "[spice_gpu]") {
    auto p = ladder(5000);
    p.inductors.push_back({"", "2", "3", "", 1e-8});
    auto t = ramp();
    t.step_s = 1e-10;
    t.loads.push_back({"1", [](double v, double) { return SpiceLoad::Stamp{0.01 * v * v * v, 0.03 * v * v}; }});
    t.loads.push_back(t.loads.front());
    t.chord = true;
    t.backend = SpiceBackend::Vulkan;
    auto r = simulate_pex_transient(p, t);
    CHECK(r.direct_solves > 4);
    if (active(r)) {
        CHECK(r.polish_steps > 0);
        CHECK(r.vulkan_factorizations < r.direct_solves);
        CHECK(r.vulkan_factorizations > 1);
        CHECK(r.peak_v < 1e-8);
    }
}

TEST_CASE("spice GPU rejects invalid input and singular reference pivots", "[spice_gpu]") {
    auto t = ramp();
    auto p = ladder(2);
    SECTION("missing return") {
        t.backend = SpiceBackend::Vulkan;
        p.resistors.erase(p.resistors.begin(), p.resistors.begin() + 2);
        p.capacitors.clear();
        CHECK_THROWS_AS(simulate_pex_transient(p, t), std::runtime_error);
        return;
    }
    SECTION("unknown") { t.probes = {"other"}; }
    SECTION("invalid step") { t.step_s = 0; }
    SECTION("invalid passive") { p.resistors.front().r_ohm = 0; }
    SECTION("unsupported") { p.mutual_inductances.emplace_back(); }
    SECTION("missing load") { t.loads.emplace_back(); }
    SECTION("drive") { t.drives.front().amperes = {NAN}; }
    SECTION("bad model") {
        t.loads.push_back({"1", [](double, double) { return SpiceLoad::Stamp{NAN, 1}; }});
        CHECK_THROWS_AS(simulate_pex_transient(p, t), std::runtime_error);
        return;
    }
    CHECK_THROWS_AS(simulate_pex_transient(p, t), std::invalid_argument);
}
}  // namespace
