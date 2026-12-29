// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_options.hpp"
#include "kr/pex_extract.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#ifdef KR_TEST_SPICE_ACCELERATE
#include "sparse_lu_accelerate.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sys/resource.h>
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <random>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using Catch::Approx;

bool cross_check() {
#ifdef _WIN32
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, "KR_TEST_NGSPICE") == 0 && n > 1;
#else
    return std::getenv("KR_TEST_NGSPICE") != nullptr;
#endif
}

kr::SpiceResult run(const std::string& deck, kr::SpiceOptions options = {}) {
    const auto result = kr::simulate_spice(deck, options);
    const auto repeat = kr::simulate_spice(deck, options);
    CAPTURE(deck);
    kr::detail::JsonValue report;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(result.json).parse(report, error));
    REQUIRE(report.obj_val.at("axis").arr_val.size() == result.axis.size());
    REQUIRE(report.obj_val.at("probes").arr_val.size() == result.probes.size());
    REQUIRE(result.passed);
    CHECK(result.json == repeat.json);
    CHECK(result.html == repeat.html);
    CHECK(result.probes.front().metrics == repeat.probes.front().metrics);
    for (const auto* key : {"input_sha256", "version", "convergence", "reltol", "abstol", "vntol", "method"}) {
        CHECK(result.json.find(key) != std::string::npos);
        CHECK(result.html.find(key) != std::string::npos);
    }
    CHECK(result.html.find("<svg") != std::string::npos);
    CHECK(result.html.find("<script") == std::string::npos);
    CHECK(result.html.find("http") == std::string::npos);
    if (cross_check()) {
        options.engine = "ngspice";
        const auto reference = kr::simulate_spice(deck, options);
        REQUIRE(reference.passed);
        CHECK(reference.json == kr::simulate_spice(deck, options).json);
        for (std::size_t i = 0; i < result.probes.size(); ++i) {
            for (const auto& [key, value] : result.probes[i].metrics) {
                CAPTURE(key, value);
                const auto other = reference.probes.at(i).metrics.at(key);
                if (key == "settling_time") CHECK(std::abs(value-other) < 30e-12);
                else if (key == "overshoot" || key == "undershoot" || key == "crosstalk_peak")
                    CHECK(other == Approx(value).margin(0.0005));
                else if (key == "final_voltage") CHECK(other == Approx(value).margin(1e-7));
                else CHECK(other == Approx(value).epsilon(0.005).margin(1e-12));
            }
        }
    }
    return result;
}

kr::GeneratedSchematicFile schematic() {
    kr::SchematicProjectSpec spec;
    auto& sheet = spec.root_sheet;
    auto part = [&](std::string ref, std::string value, double x, std::string top, std::string bottom) {
        kr::SchematicSymbol symbol;
        symbol.lib_id = "Device:R";
        symbol.reference = ref;
        symbol.value = value;
        symbol.x_mm = x;
        symbol.y_mm = 50;
        sheet.symbols.push_back(symbol);
        kr::SchematicGlobalLabel label;
        label.x_mm = x;
        label.y_mm = 46.19;
        label.text = top;
        sheet.global_labels.push_back(label);
        label.y_mm = 53.81;
        label.text = bottom;
        sheet.global_labels.push_back(label);
    };
    part("R1", "50", 10, "IN", "A");
    part("R2", "50", 20, "A", "GND");
    part("R3", "50", 30, "GND", "B");
    part("R4", "50", 40, "B", "GND");
    return kr::generate_schematic_project(spec).at(0);
}

std::string coupled_pex(bool large = false) {
    const auto pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (general (thickness 1.54))
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (31 "B.Cu" signal))
      (setup (stackup
       (layer "F.Cu" (type "copper") (thickness 0.035))
       (layer "dielectric 1" (type "prepreg") (thickness 0.2) (epsilon_r 4.5))
       (layer "In1.Cu" (type "copper") (thickness 0.035))
       (layer "dielectric 2" (type "core") (thickness 1) (epsilon_r 4.5))
       (layer "In2.Cu" (type "copper") (thickness 0.035))
       (layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 4.5))
       (layer "B.Cu" (type "copper") (thickness 0.035))))
      (net 1 "A") (net 2 "B")
      (footprint "T:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
        (pad "2" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "A")))
      (footprint "T:R" (layer "F.Cu") (at 20 10) (property "Reference" "R2")
        (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "A")))
      (footprint "T:R" (layer "F.Cu") (at 10 10.4) (property "Reference" "R3")
        (pad "2" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 2 "B")))
      (footprint "T:R" (layer "F.Cu") (at 20 10.4) (property "Reference" "R4")
        (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 2 "B")))
      (segment (start 10 10) (end 20 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 10 10.4) (end 20 10.4) (width 0.2) (layer "F.Cu") (net 2))))");
    kr::PexOptions options;
    if (large) options.segments_per_wavelength = 6000;  // 200 sections per line at the 50 um limit.
    const auto pex = kr::extract_pex(pcb, options);
    REQUIRE(pex.ok);
    REQUIRE(pex.ports.size() == 4);
    REQUIRE_FALSE(pex.mutual_inductances.empty());
    if (large) REQUIRE(pex.inductors.size() >= 400);
    return kr::format_pex_spice_subckt(pex);
}
}  // namespace

TEST_CASE("SPICE RC cutoff and signed DC sweep", "[spice_sim]") {
    const std::string rc = "Vin in 0 dc 1 ac 1\nR1 in out 1k\nC1 out 0 100n\n.probe out\n";
    const auto ac = run(rc + ".ac dec 100 1 1meg\n.assert bandwidth out 1590 1593\n.end\n");
    CHECK(ac.probes[0].metrics.at("bandwidth") == Approx(1/(2*std::numbers::pi*1e-4)).epsilon(.005));
    const auto dc = run(rc + ".dc Vin 1 -1 -.5\n.assert dc_voltage out -1.01 -.99\n");
    REQUIRE(dc.axis.size() == 5);
    CHECK(dc.probes[0].samples.at(2).real() == Approx(0));
    CHECK(dc.probes[0].samples.at(4).real() == Approx(-1));
}

TEST_CASE("SPICE inverting amplifier and open loop phase margin", "[spice_sim]") {
    const std::string amp = "V1 in 0 .1 ac 1\nRin in neg 1k\nRf out neg 10k\n"
                            "E1 raw 0 0 neg 100k\nRp raw out 1\nCp out 0 1u\n.probe out\n";
    const auto op = run(amp + ".op\n.assert dc_voltage out -1.001 -.999");
    CHECK(op.probes[0].samples[0].real() == Approx(-1).epsilon(.001));
    const auto ac = run(amp + ".ac lin 5 1 5\n.assert gain out 9.99 10.01");
    CHECK(ac.probes[0].samples.front().real() == Approx(-10).epsilon(.001));
    // Open the loop and apply a unit signal to the positive input.
    const auto loop = run("V1 in 0 ac 1\nG1 0 out in 0 .1\nR1 out 0 1k\nC1 out 0 1u\n"
                          ".ac dec 60 1 1meg\n.probe out\n.assert phase_margin out 90 91");
    CHECK(loop.probes[0].metrics.at("phase_margin") == Approx(90.573).margin(.01));
}

TEST_CASE("SPICE thermal noise and input noise of a voltage amplifier", "[spice_sim]") {
    const auto r = run("V1 in 0 ac 1 white 3n\nR1 in a 1k\nEamp out 0 a 0 10\n"
                       ".noise v(out) V1 dec 50 10 10k\n.assert rms_noise out 5u 5.1u");
    const double density = 10*std::sqrt(4*1.380649e-23*300.15*1000+9e-18);
    const auto& m = r.probes[0].metrics;
    CHECK(m.at("spot_noise") == Approx(density).epsilon(.01));
    CHECK(m.at("rms_noise") == Approx(density*std::sqrt(9990.)).epsilon(.01));
}

TEST_CASE("SPICE connects the four schematic pins to the coupled PEX lines", "[spice_sim]") {
    const auto file = schematic();
    const auto netlist = kr::extract_schematic_netlist_memory(file.relative_path, {{file.relative_path, file.content}});
    REQUIRE(netlist.components.size() == 4);
    kr::SpiceOptions settings;
    settings.schematic = &netlist;
    const std::string input = "V1 IN GND 1 ac 1\n";
    const std::string pulse = "V1 IN 0 pulse(0 1 100p 200p 200p 3n 5n)\n.tran 1p 3n\n";
    for (bool extracted : {false, true}) {
        if (extracted) settings.pex = coupled_pex();
        const std::string a = extracted ? "r2.1" : "a";
        const std::string b = extracted ? "r4.1" : "b";
        const auto deck = input + ".probe " + a + "\n";
        run(deck + ".op\n.assert dc_voltage " + a + " .49 .501", settings);
        run(deck + ".dc V1 0 1 .25", settings);
        run(deck + ".ac dec 5 1k 1meg", settings);
        run(input + ".noise v(" + a + ") V1 lin 5 1k 10k", settings);
        const auto wave = run(pulse + ".probe " + a + " " + b + "\n.assert final_voltage " + a +
                              " .49 .501\n.assert settling_time " + a + " 290p 900p\n.assert overshoot " + a +
                              " 0 .1\n.assert undershoot " + a + " 0 .1\n.assert crosstalk_peak " + b +
                              (extracted ? " .068 .071" : " 0 0"), settings);
        CHECK(wave.probes.front().samples.front().real() == 0);
        CHECK(wave.probes.front().samples.back().real() == Approx(.5).margin(.01));
        if (extracted) {
            CHECK(wave.probes.at(1).metrics.at("crosstalk_peak") > 1e-6);
            CHECK(wave.probes.front().samples.at(200).real() < .23);
        }
    }
    settings.pex = ".subckt pins R1.2\n+ bogus\nR1 R1.2 bogus 1\n.ends";
    CHECK_THROWS_WITH(kr::simulate_spice(input + ".op\n.probe a", settings), "Unknown schematic pin: bogus");
    settings.pex = ".subckt pins R1.2 R3.2\nR1 R1.2 R3.2 1\n.ends";
    CHECK_THROWS_WITH(kr::simulate_spice(input + ".op\n.probe a", settings), "PEX connectivity differs at r3.2");
    settings.pex = ".subckt pins R1.2 R2.1\nC1 R1.2 R2.1 1p\n.ends";
    CHECK_THROWS_WITH(kr::simulate_spice(input + ".op\n.probe a", settings), "PEX connectivity differs at r2.1");
}

TEST_CASE("Sparse SPICE resolves both probes of a large coupled PEX circuit", "[spice_sim][sparse_lu]") {
    const auto file = schematic();
    const auto netlist = kr::extract_schematic_netlist_memory(file.relative_path, {{file.relative_path, file.content}});
    kr::SpiceOptions options;
    options.schematic = &netlist;
    options.pex = coupled_pex(true);
    const std::string deck = "V1 IN 0 pulse(0 1 10p 200p 200p 3n 5n)\n.tran .5p 1n\n"
                             ".probe r2.1 r4.1\n.assert final_voltage r2.1 .49 .51";
    const auto wave = kr::simulate_spice(deck, options);
    CAPTURE(wave.probes.at(0).metrics.at("final_voltage"));
    REQUIRE(wave.passed);
    REQUIRE(wave.json.find("\"solver\":\"sparse-lu\"") != std::string::npos);
    REQUIRE(wave.probes.size() == 2);
    CHECK(wave.probes[1].metrics.at("crosstalk_peak") > .01);
    REQUIRE(wave.axis.size() == 2001);
    kr::detail::JsonValue report;
    std::string parse_error;
    REQUIRE(kr::detail::StrictJsonParser(wave.json).parse(report, parse_error));
    const auto& stats = report.obj_val.at("convergence").obj_val;
    CHECK(stats.at("fill").num_val < 10*stats.at("nonzeros").num_val);
    CHECK(stats.at("factorizations").num_val == 2);
    CHECK(stats.at("max_scaled_residual").num_val <= 1);
    if (!cross_check()) return;

    options.engine = "ngspice";
    const auto reference = kr::simulate_spice(deck, options);
    REQUIRE(reference.passed);
    REQUIRE(reference.axis.front() == 0);
    REQUIRE(reference.axis.back() == Approx(wave.axis.back()));
    for (std::size_t p = 0; p < wave.probes.size(); ++p) {
        const auto& y = reference.probes.at(p).samples;
        double squares = 0, peak = 0;
        std::size_t j = 1;
        for (std::size_t i = 0; i < wave.axis.size(); ++i) {
            const double t = wave.axis[i];
            while (j+1 < y.size() && reference.axis[j] < t) ++j;
            const double f = (t-reference.axis[j-1])/(reference.axis[j]-reference.axis[j-1]);
            const auto v = y[j-1] + f*(y[j]-y[j-1]);
            const double error = std::abs(wave.probes[p].samples.at(i)-v);
            squares += error*error;
            peak = std::max(peak, error);
        }
        CAPTURE(p);
        CHECK(std::sqrt(squares/wave.axis.size()) <= .001);
        CHECK(peak <= .005);
    }
}

TEST_CASE("SPICE rejects incomplete models, singular matrices and missing metrics", "[spice_sim]") {
    CHECK_THROWS_WITH(kr::simulate_spice("Q1 x y z unknown\n.op\n.probe x"), "Missing SPICE model for q1");
    CHECK_THROWS_WITH(kr::simulate_spice("I1 x 0 1\n.op\n.probe x"), "Singular SPICE matrix at pivot 1");
    if (cross_check()) {
        kr::SpiceOptions options;
        options.engine = "ngspice";
        CHECK_THROWS_AS(kr::simulate_spice("I1 x 0 1\n.op\n.probe x", options), std::runtime_error);
    }
    const std::string divider = "I1 0 x 1m\nR1 x 0 1k\n.probe x\n";
    CHECK_FALSE(kr::simulate_spice(divider + ".op\n.assert dc_voltage x 0 .9").passed);
    CHECK_THROWS(kr::simulate_spice(divider + ".ac lin 2 1 2\n.assert bandwidth x 0 1"));
    for (const auto* bad : {".dc I1 0 1 0", ".tran 1p 1", ".op\n.op", ".ac dec 1 0 1", ".op\nR1 n n 1",
                            ".op\n.probe missing", ".op\nC2 x 0 nan", ".op\nK1 L1 L2 .1", ".include foo",
                            ".op\nV2 n 0 pulse(0 1 0 0 0 0 0)", ".noise v(x) I2 lin 10 1 2"})
        CHECK_THROWS(kr::simulate_spice(divider + bad));
}

TEST_CASE("SPICE optional analyses require explicit ports, units and drive", "[spice_sim][item479]") {
    const std::string input = "V1 in 0 .6\nR1 in out 50\n";
    const std::string ports = ".port 1 in 0 50\n.port 2 out 0 50\n";
    const std::string sweep = ".sp lin 3 1k 2k Hz";
    CHECK_THROWS_WITH(kr::simulate_spice(input + ports + sweep), "This analysis requires --spice-engine ngspice");
    kr::SpiceOptions ng;
    ng.engine = "ngspice";
    for (const std::string bad : {
             ".port 2 out 0 50\n.port 1 in 0 50", ".port 1 in 0 50\n.port 1 out 0 50",
             ".port 1 in 0", ".port 1 in 0 -1", ".port 1 in 0 50",
             ".port 1 in 0 50\n.port 2 in gnd 50", ".port 1 in 0 50\n.port 2 x 0 50",
             ".port 1 in 0 50\n.port 2 out in 50"})
        CHECK_THROWS(kr::simulate_spice(input + bad + "\n" + sweep, ng));
    for (const std::string bad : {".sp lin 3 1k 2k", ".sp lin 2 1k 2k Hz", ".sp dec 1 1k 2k Hz",
                                  ".sp lin 3 1k 2k Hz\n.assert gain out 0 1", ".pz in 0 out 0 vol pz rad/s",
                                  ".op\n.probe out"})
        CHECK_THROWS(kr::simulate_spice(input + ports + bad, ng));
    for (const std::string bad : {".pz in 0 out 0 vol pz", ".pz in 0 out 0 vol pz Hz",
                                  ".pz in 0 out out vol pol rad/s", ".pz in 0 out 0 cur zer rad/s\n.port 1 in 0 50",
                                  ".disto dec 2 1k 10k Hz V1 1m 2", ".probe out\n.disto dec 2 1k 10k Hz V1 1m 4",
                                  ".probe out\n.disto dec 2 1k 10k Hz V1 0 3", ".probe out\n.disto dec 2 1k 10k Hz V2 1m 3",
                                  "D1 out 0 d\n.probe out\n.disto dec 2 1k 10k Hz V1 1m 3",
                                  ".model d D(IS=1p N=1)\n.op\n.probe out", ".model d D(IS=1p B=1)",
                                  "D1 out 0 d\n.op\n.probe out"})
        CHECK_THROWS(kr::simulate_spice(input + bad, ng));
}

TEST_CASE("ngspice preserves S port order, roots and the selected harmonic", "[spice_sim][item479]") {
    const std::string rc = "R1 in out 1k\nRbias in 0 1meg\nC1 out 0 1u\n";
    const std::string drive = "V1 in 0 .6\nR1 in out 1k\n.probe out\n";
    const std::string sweep = ".disto dec 2 1k 10k Hz V1 10m ";
    CHECK_THROWS_WITH(kr::simulate_spice(rc + ".pz in 0 out 0 vol pol rad/s"),
                      "This analysis requires --spice-engine ngspice");
    CHECK_THROWS_WITH(kr::simulate_spice(drive + sweep + "2"), "This analysis requires --spice-engine ngspice");
    if (!cross_check()) return;
    kr::SpiceOptions ng;
    ng.engine = "ngspice";
    const auto solve = [&](const std::string& deck) {
        const auto result = kr::simulate_spice(deck, ng);
        INFO(result.diagnostic);
        REQUIRE(result.passed);
        kr::detail::JsonValue report;
        std::string error;
        REQUIRE(kr::detail::StrictJsonParser(result.json).parse(report, error));
        CHECK(result.json.find("\"status\":\"converged\"") != std::string::npos);
        CHECK(result.html.find("converged") != std::string::npos);
        CHECK(result.json == kr::simulate_spice(deck, ng).json);
        return result;
    };
    const std::string series = "R1 in out 50\n";
    const std::string ports = ".port 1 in 0 50\n.port 2 out 0 50\n.sp lin 3 1k 2k Hz";
    const auto s = solve(series + ports);
    REQUIRE(s.probes.size() == 4);
    CHECK(s.probes[0].node == "S11");
    CHECK(s.probes[2].node == "S21");
    CHECK(std::abs(s.probes[0].samples.at(0)-1./3) < .001);
    CHECK(std::abs(s.probes[2].samples.at(0)-2./3) < .001);
    const auto shunt = series + "R2 in 0 50\n";
    const auto forward = solve(shunt + ports);
    const auto reverse = solve(shunt + ".port 1 out 0 50\n.port 2 in 0 50\n.sp lin 3 1k 2k Hz");
    CHECK(forward.probes[0].samples.at(0).real() == Approx(-.2));
    CHECK(reverse.probes[0].samples.at(0).real() == Approx(.2));
    CHECK(reverse.json.find("\"order\":1,\"positive\":\"out\"") != std::string::npos);
    const auto unequal = solve(series + ".port 1 in 0 50\n.port 2 out 0 75\n.sp lin 3 1k 2k Hz");
    CHECK(unequal.probes[0].samples.at(0).real() == Approx(3./7));
    CHECK(unequal.json.find("\"reference_ohms\":75") != std::string::npos);
    const auto one_way = solve("R1 in 0 50\nR2 out 0 50\nG1 out 0 in 0 20m\n" + ports);
    CHECK(std::abs(one_way.probes[1].samples.at(0)) < 1e-10);
    CHECK(one_way.probes[2].samples.at(0).real() == Approx(-.5));
    const auto roots = solve(rc + "Rload out 0 1k\nC2 in out 2u\n.pz in 0 out 0 vol pz rad/s");
    REQUIRE(roots.probes.size() == 2);
    CHECK(roots.probes[0].node == "pole(1)");
    CHECK(roots.probes[1].node == "zero(1)");
    CHECK(roots.probes[0].samples.at(0).real() == Approx(-2000./3).epsilon(.01));
    CHECK(roots.probes[1].samples.at(0).real() == Approx(-500).epsilon(.01));
    const auto pair = solve("R1 in mid 10\nL1 mid out 1m\nC1 out 0 1u\nR2 in 0 1meg\n"
                            ".pz in 0 out 0 vol pol rad/s");
    const auto first = pair.probes.at(0).samples.at(0);
    CHECK(std::abs(first.imag()) == Approx(std::sqrt(975e6)));
    CHECK(pair.probes.at(1).samples.at(0) == std::conj(first));
    const auto diode = drive + "D1 out 0 dm\n.model dm D(IS=1e-14 N=1)\n" + sweep;
    const auto h2 = solve(diode + "2"), h3 = solve(diode + "3");
    CHECK(h2.json.find("\"harmonic_order\":2") != std::string::npos);
    CHECK(h3.json.find("\"harmonic_order\":3") != std::string::npos);
    CHECK(h3.json.find("\"source\":\"v1\"") != std::string::npos);
    CHECK(h2.probes.at(0).samples.at(0).real() == Approx(-1.04477549e-4).epsilon(.01));
    CHECK(h3.probes.at(0).samples.at(0).real() == Approx(2.01892605e-6).epsilon(.01));
    const auto linear = solve(drive + sweep + "2");
    CHECK(std::abs(linear.probes.at(0).samples.at(0)) == 0);
    const auto failed = kr::simulate_spice(rc + ".pz in 0 out 0 vol zer rad/s", ng);
    CHECK_FALSE(failed.passed);
    CHECK(failed.axis.empty());
    CHECK(failed.probes.empty());
    CHECK(failed.json.find("\"status\":\"failed\"") != std::string::npos);
    CHECK(failed.html.find("PASS") == std::string::npos);
    // ngspice 42 exits successfully and writes the pole despite a singular bias matrix.
    const auto singular = kr::simulate_spice("R1 a b 1k\nC1 b 0 1u\n.pz a 0 b 0 vol pz rad/s", ng);
    CHECK_FALSE(singular.passed);
    CHECK(singular.probes.empty());
    CHECK(singular.json.find("\"status\":\"failed\"") != std::string::npos);
    const auto file = fs::temp_directory_path()/("spice-roots-" + std::to_string(std::random_device{}()) + ".cir");
    std::ofstream(file) << rc << ".pz in 0 out 0 vol zer rad/s\n";
    std::ostringstream out, err;
    CHECK(kr::run_cli({"--spice", file.string(), "--spice-engine", "ngspice"}, out, err) == kr::kExitSimulationFailed);
    CHECK(out.str().find("\"passed\":false") != std::string::npos);
    CHECK(err.str().find("ngspice .pz failed") != std::string::npos);
    fs::remove(file);
}

TEST_CASE("SPICE pulse includes the fall, the next period and a short final step", "[spice_sim]") {
    const auto wave = kr::simulate_spice("I1 0 x pulse(0 2m 0 2n 2n 1n 6n)\nR1 x gnd 1k\n"
                                        ".tran 1n 7.5n\n.probe x");
    REQUIRE(wave.axis.size() == 9);
    CHECK(wave.axis.back() == Approx(7.5e-9));
    const std::vector<double> expected{0, 1, 2, 2, 1, 0, 0, 1, 1.5};
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK(wave.probes[0].samples.at(i).real() == Approx(expected[i]).margin(1e-12));
}

TEST_CASE("SPICE CLI preserves inputs and produces identical reports with one or four threads", "[spice_sim][sparse_lu]") {
    const auto dir = fs::temp_directory_path()/("spice-test-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    const auto file = schematic();
    const auto sch = (dir/file.relative_path).string(), deck = (dir/"test.cir").string();
    const auto pex = (dir/"test.spice").string(), json = (dir/"test.json").string(), html = (dir/"test.html").string();
    std::ofstream(sch, std::ios::binary) << file.content;
    const bool large = GENERATE(false, true);
    std::ofstream(pex) << coupled_pex(large);
    std::ostringstream out, err;
    const auto invoke = [&](const std::string& threads, const std::string& dest) {
        return kr::run_cli({"--spice", deck, "--spice-pex", pex, "--spice-schematic", sch, "--threads", threads,
                            "--spice-engine", "native", "--report", dest, "--report-html", html}, out, err);
    };
    for (const auto* command : {".op\n.probe r2.1", ".dc V1 0 1 .2\n.probe r2.1",
                                ".ac lin 10 1 1meg\n.probe r2.1", ".tran 1p 100p\n.probe r2.1 r4.1",
                                ".noise v(r2.1) V1 dec 5 10 1k"}) {
        std::ofstream(deck) << "V1 IN 0 ac 1 pulse(0 1 10p 40p 40p 200p 500p)\n" << command << '\n';
        REQUIRE(invoke("1", json) == 0);
        const auto first = kr::read_file(json), page = kr::read_file(html);
        CHECK((first.find("\"solver\":\"sparse-lu\"") != std::string::npos) == large);
        REQUIRE(invoke("4", json) == 0);
        CHECK(kr::read_file(json) == first);
        CHECK(kr::read_file(html) == page);
    }
    CHECK(invoke("1", sch) == kr::kExitUsage);
    CHECK(kr::read_file(sch) == file.content);
    CHECK(kr::run_cli({"--spice-engine", "native"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--spice"}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--spice", deck, "--output", json}, out, err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--spice", deck}, out, err) == kr::kExitSimulationFailed);
    std::ofstream(deck) << "V1 IN 0 1\n.op\n.probe in\n.assert dc_voltage in 2 3\n";
    CHECK(kr::run_cli({"--spice", deck}, out, err) == kr::kExitSimulationFailed);
    CHECK(out.str().find("\"passed\":false") != std::string::npos);
    fs::remove_all(dir);
}

TEST_CASE("SPICE interpolation, directed crossings and unwrapped phase", "[spice_sim][item513]") {
    using kr::SpiceEdge;
    using kr::SpiceWaveform;
    const std::vector<double> x{0,1,2,3,4}, v{-1,1,1,-3,0};
    const SpiceWaveform wave(x, v);
    CHECK(wave.at(.5).real() == 0);
    CHECK(wave.at(2).real() == 1);
    CHECK(wave.crossing(0).value() == .5);
    CHECK(wave.crossing(1, SpiceEdge::rise).value() == 1);
    CHECK(wave.crossing(0, SpiceEdge::fall).value() == 2.25);
    CHECK_FALSE(wave.crossing(-4));
    CHECK(wave.ripple() == 4);
    CHECK(wave.overshoot() == 1);
    CHECK(wave.settling_time(0, .1).value() == 4);
    CHECK(wave.settling_time(0, 3).value() == 0);
    CHECK_FALSE(wave.settling_time(1, .1));
    CHECK_THROWS(wave.at(-1));
    CHECK_THROWS(wave.at(5));
    CHECK_THROWS(wave.settling_time(0, -1));
    CHECK_THROWS(SpiceWaveform(x, v, true));
    const std::vector<double> reverse{5,4,3,2,1}, bad{1,2,1,3,4};
    CHECK(SpiceWaveform(reverse, v).at(2.5).real() == -1);
    CHECK_THROWS(SpiceWaveform(bad, v));
    const std::vector<double> hz{1,100}, gain{2,1};
    CHECK_THROWS(SpiceWaveform(hz, v));
    const SpiceWaveform log_wave(hz, gain, true);
    CHECK(log_wave.at(10).real() == Approx(1.5));
    CHECK(log_wave.crossing(1.5).value() == Approx(10));
    CHECK(log_wave.bandwidth().value() == Approx(10));
    CHECK(SpiceWaveform(hz, gain).bandwidth().value() == Approx(50.5));
    const double rad = std::numbers::pi/180;
    const std::vector<std::complex<double>> loop{std::polar(2., -170*rad), std::polar(.5, 150*rad)};
    const SpiceWaveform ac(hz, loop, true);
    CHECK(std::abs(ac.at(10)-(loop[0]+loop[1])*.5) < 1e-12);
    CHECK(ac.crossing(1.25).value() == Approx(10));
    CHECK(ac.phase_margin().value() == Approx(-10).margin(1e-10));
    CHECK(ac.rms_noise() == Approx(std::sqrt(99*4.25/2)));
    CHECK_FALSE(SpiceWaveform(hz, std::vector<double>{.5, .75}).phase_margin());
}

TEST_CASE("SPICE Butterworth LC response and divider tolerance corners", "[spice_sim][item513]") {
    // R = sqrt(2 L/C). The half-power point is 1/(2 pi sqrt(LC)).
    const std::string deck = "V1 in 0 ac 1\nR1 in mid 44.7213595499958\nL1 mid out 1m\n"
                             "C1 out 0 1u\n.ac lin 1001 1 10001\n.probe out";
    const auto full = run(deck);
    const auto corner = full.probes[0].metrics.at("bandwidth");
    CHECK(corner == Approx(1/(2*std::numbers::pi*std::sqrt(1e-9))).epsilon(.00001));
    kr::SpiceOptions sparse;
    sparse.max_points = 11;
    const auto reduced = run(deck, sparse);
    CHECK(reduced.axis.size() <= 11);
    CHECK(reduced.probes[0].metrics.at("bandwidth") == corner);
    for (int r : {990, 1010}) {
        const int bottom = 2000-r;
        const auto divider = run("V1 in 0 5\nR1 in out " + std::to_string(r) + "\nR2 out 0 " +
                                 std::to_string(bottom) + "\n.op\n.probe out");
        CHECK(divider.probes[0].metrics.at("dc_voltage") == Approx(5.*bottom/2000));
    }
}

TEST_CASE("SPICE load step dip and settling agree with the output RC", "[spice_sim][item513]") {
    // Regulator with 1 ohm output resistance, 1 uF and a 100 mA step.
    // The voltage drop is 100 mV and the 2% time is tau*ln(50).
    const std::string deck = "V1 reg 0 3.3\nR1 reg out 1\nC1 out 0 1u\n"
                             "I1 out 0 pulse(0 100m 1u 1n 1n 25u 50u)\n"
                             ".tran 1n 20u\n.probe out\n.assert ripple out .0999 .1001";
    kr::SpiceOptions options;
    options.max_points = 8;
    for (int i = 0; i <= static_cast<int>(cross_check()); ++i) {
        if (i) options.engine = "ngspice";
        const auto result = kr::simulate_spice(deck, options);
        REQUIRE(result.passed);
        REQUIRE(result.axis.size() <= 8);
        const auto& m = result.probes[0].metrics;
        CHECK(m.at("ripple") == Approx(.1).margin(1e-6));
        CHECK(m.at("final_voltage") == Approx(3.2).margin(1e-6));
        CHECK(m.at("settling_time") == Approx(1e-6*(1+std::log(50.))).margin(5e-9));
    }
}

TEST_CASE("SPICE standard values minimize the measured error on each engine", "[spice_sim][item513]") {
    const std::string deck = "V1 in 0 ac 1\nR1 in out 1k\nC1 out 0 100n\n"
                             ".ac dec 100 10 100k\n.probe out\n.assert bandwidth out 960 1090";
    kr::SpiceOptions options;
    options.max_points = 9;
    for (const auto& [series, r] : std::map<std::string,int>{{"E12",1500},{"E24",1600},{"E96",1580}}) {
        options.tune = "R1," + series + ",1.5k,1.65k,bandwidth,out,1k";
        const auto best = run(deck, options);
        CHECK(best.probes.at(0).metrics.at("bandwidth") == Approx(1/(2*std::numbers::pi*r*1e-7)).epsilon(.001));
        CHECK(best.json.find("\"value\":" + std::to_string(r) + ",") != std::string::npos);
        CHECK(best.html.find("\"tuning\"") != std::string::npos);
    }
    for (const auto* spec : {"missing", "X1,E12,1k,2k,gain,out,1", "V1,E24,1k,2k,gain,out,1",
                             "R1,E48,1k,2k,gain,out,1", "R1,E12,1k,2k,bad,out,10",
                             "R1,E12,1k,2k,gain,x,1", "R1,E12,1001,1002,gain,out,1"}) {
        options.tune = spec;
        CHECK_THROWS(kr::simulate_spice(deck, options));
    }
    options.tune = "R1,E24,1k,1.1k,dc_voltage,in,1";
    CHECK(kr::simulate_spice("V1 in 0 1\nR1 in 0 1k\n.op\n.probe in", options).json.find(
        "\"value\":1000,") != std::string::npos);
}

TEST_CASE("SPICE two million transient samples keep isolated extrema and aligned probes", "[spice_sim][item513]") {
    const std::string deck = "V1 a 0 pulse(0 7 1234566.25 .75 .75 .125 3meg)\n"
                             "V2 b 0 pulse(0 -4 1234570.25 .75 .75 .125 3meg)\n"
                             ".tran 1 1999999\n.probe a b\n.assert ripple a 7 7\n.assert undershoot b 4 4";
    kr::SpiceOptions settings;
    settings.max_points = 102;
    const auto result = kr::simulate_spice(deck, settings);
    REQUIRE(result.passed);
    CHECK(result.json.find("\"accepted_points\":2000000") != std::string::npos);
    CHECK(result.axis.size() <= settings.max_points);
    CHECK(result.axis.front() == 0);
    CHECK(result.axis.back() == 1999999);
    CHECK(std::is_sorted(result.axis.begin(), result.axis.end()));
    CHECK(result.probes[0].metrics.at("settling_time") == 1234568);
    CHECK(result.probes[1].metrics.at("settling_time") == 1234572);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& samples = result.probes[i].samples;
        REQUIRE(samples.size() == result.axis.size());
        const double peak = i ? -4 : 7;
        const auto at = std::find(samples.begin(), samples.end(), std::complex<double>(peak));
        REQUIRE(at != samples.end());
        const auto index = static_cast<std::size_t>(at-samples.begin());
        CHECK(result.axis[index] == (i ? 1234571 : 1234567));
        CHECK(result.probes[1-i].samples[index].real() == 0);
    }
    if (cross_check()) {
        settings.engine = "ngspice";
        const auto ng = kr::simulate_spice(deck, settings);
        REQUIRE(ng.passed);
        CHECK(ng.axis.size() <= settings.max_points);
        CHECK(ng.probes[0].metrics.at("ripple") == Approx(7));
        CHECK(ng.probes[1].metrics.at("undershoot") == Approx(4));
    }
}

TEST_CASE("SPICE decimation keeps every bin extremum on repeated sweeps", "[spice_sim][item513]") {
    const std::string deck = "V1 a 0 pulse(-1 2 0 4 5 1 11)\n.tran 1 100\n.probe a";
    const auto full = kr::simulate_spice(deck);
    kr::SpiceOptions options;
    options.max_points = 16;
    const auto small = kr::simulate_spice(deck, options);
    CHECK(small.json == kr::simulate_spice(deck, options).json);
    CHECK(small.probes[0].metrics == full.probes[0].metrics);
    REQUIRE(small.axis.size() <= 16);
    const auto& v = full.probes[0].samples;
    for (std::size_t i = 0; i < 7; ++i) {
        auto [lo, hi] = std::minmax_element(v.begin()+i*v.size()/7, v.begin()+(i+1)*v.size()/7,
            [](auto a, auto b) { return a.real() < b.real(); });
        for (auto it : {lo, hi}) {
            const auto x = full.axis[static_cast<std::size_t>(it-v.begin())];
            CHECK(std::binary_search(small.axis.begin(), small.axis.end(), x));
        }
    }
    options.max_points = 2;
    CHECK(kr::simulate_spice(deck, options).axis.size() == 2);
    CHECK_THROWS(kr::simulate_spice(deck + " b\nV2 b 0 2", options));
    options.max_points = 1;
    CHECK_THROWS(kr::simulate_spice(deck, options));
}

TEST_CASE("SPICE local model lint rejects unsafe imports and pins the bytes", "[spice_sim][item513]") {
    const std::string valid = "* Local library\n.subckt driver a b params: r=5\n"
                              "R1 a n {r*scale}\nD1 n b dm\n.ends\n.param scale=1\n.model dm D\n+ (IS=1p)\n";
    const auto dir = fs::temp_directory_path()/("model-test-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    const auto model = (dir/"vendor.lib").string(), record = model + ".source.json";
    std::ostringstream out, err;
    const auto lint = [&] { return kr::run_cli({"--lint-spice-model", model}, out, err); };
    for (const auto* invalid : {"<!DOCTYPE html><form>Login</form>\n.model d D", ".protect\n.model d D\n.unprotect",
                                ".subckt a p n\nI1 p n 1Adc\n.ends", ".subckt a p n\nD1 p n missing\n.ends",
                                ".subckt a p n\nR1 p n {missing*2}\n.ends", ".model X D\nX1 a b unknown",
                                ".subckt a p n\nR1 p n 10", ".model x D\nD1 p n", "not a library"}) {
        CAPTURE(invalid);
        std::ofstream(model, std::ios::binary) << invalid;
        CHECK(lint() == kr::kExitSimulationFailed);
        CHECK_FALSE(fs::exists(record));
    }
    CHECK_THROWS(kr::lint_spice_model(std::string(".model dm D") + '\0'));
    CHECK_THROWS(kr::lint_spice_model(valid, "[]"));
    CHECK_THROWS(kr::lint_spice_model(valid, "{\"license\":1}"));
    const auto extra = kr::lint_spice_model(valid, R"({"manufacturer":{"part":"D1"}})");
    CHECK(extra.find(R"("manufacturer":{"part":"D1"})") != std::string::npos);
    CHECK(kr::lint_spice_model(valid, extra) == extra);
    CHECK_NOTHROW(kr::lint_spice_model(".param x={1 + 2} y = 5\n.model dm D(IS={x*y})"));
    CHECK_THROWS(kr::lint_spice_model(".param broken=\n.model dm D"));
    const auto initial = kr::lint_spice_model(valid);
    CHECK(initial.find("\"url\":null") != std::string::npos);
    CHECK(kr::lint_spice_model(valid, initial) == initial);
    std::ofstream(model, std::ios::binary) << valid;
    std::ofstream(record) << R"({"url":"https://example.org/d.lib","license":"MIT","fetched_at":"2026-12-27T00:00:00Z"})";
    REQUIRE(lint() == 0);
    const auto saved = kr::read_file(record);
    CHECK(saved == out.str());
    CHECK(saved.find(kr::input_sha256(valid)) != std::string::npos);
    CHECK(saved.find("https://example.org/d.lib") != std::string::npos);
    CHECK(saved.find("MIT") != std::string::npos);
    CHECK(saved.find("2026-12-27T00:00:00Z") != std::string::npos);
    CHECK(lint() == 0);
    std::ofstream(model, std::ios::app) << "* different\n";
    CHECK(lint() == kr::kExitSimulationFailed);
    CHECK(kr::read_file(record) == saved);
    CHECK(kr::run_cli({"--lint-spice-model", model, "--spice", model}, out, err) == kr::kExitUsage);
    std::ofstream(model) << "V1 in 0 ac 1\nR1 in out 1k\nC1 out 0 100n\n.ac dec 20 10 100k\n.probe out\n";
    CHECK(kr::run_cli({"--spice", model, "--spice-max-points", "9", "--spice-tune",
                       "R1,E24,1k,2k,bandwidth,out,1k"}, out, err) == 0);
    CHECK(out.str().find("\"value\":1600,") != std::string::npos);
    CHECK(kr::run_cli({"--spice", model, "--spice-max-points", "1x"}, out, err) == kr::kExitUsage);
    fs::remove_all(dir);
}

TEST_CASE("SPICE GUI uses separate analysis and local model checks", "[spice_sim][item513]") {
    kr::GuiOptionState state;
    state.set_string("lint_spice_model", "amp.lib");
    CHECK_FALSE(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    const std::vector<std::string> lint{"--lint-spice-model", "amp.lib"};
    CHECK(kr::gui_build_cli_args(state) == lint);
    state.set_string("spice", "filter.cir");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
    state.set_string("lint_spice_model", "");
    state.set_int("spice_max_points", 12);
    state.set_string("spice_tune", "R1,E24,1k,2k,bandwidth,out,1k");
    const std::vector<std::string> args{"--spice", "filter.cir", "--spice-max-points", "12",
                                        "--spice-tune", "R1,E24,1k,2k,bandwidth,out,1k"};
    CHECK(kr::gui_build_cli_args(state) == args);
    state.set_string("spice", "");
    CHECK(kr::gui_has_validation_errors(kr::gui_validate_state(state)));
}
#ifdef KR_TEST_SPICE_ACCELERATE
TEST_CASE("Accelerate advances independent circuit histories and preserves assertions",
          "[sparse_lu_accelerate][lu_parity][lu_circuits]") {
    using namespace kr;
    if (spice_accelerate_support() == AccelerateSupport::unavailable) SKIP("No sparse LU");
    auto compare = [](const char* name, const std::string& deck, const SpiceOptions& options = {},
                      AccelerateOptions config = {}) {
        CAPTURE(name, config.order, config.scaling);
        const auto run = [&](const AccelerateOptions* backend) {
            try {
                return detail::trial_spice_lu(deck, options, backend);
            } catch (AccelerateStatus status) {
                FAIL("Accelerate rejected circuit with status " << static_cast<int>(status));
                throw;
            }
        };
        detail::CircuitTrial a, b;
        if (std::getenv("KR_ACCELERATE_FIRST")) {
            b = run(&config);
            a = run(nullptr);
        } else {
            a = run(nullptr);
            b = run(&config);
        }
        const auto& stats = b.stats;
        REQUIRE(a.wave.passed);
        REQUIRE(b.wave.passed == a.wave.passed);
        REQUIRE(b.wave.axis == a.wave.axis);
        REQUIRE(b.wave.probes.size() == a.wave.probes.size());
        CHECK(stats.solves == a.wave.axis.size());
        CHECK(stats.worst <= 1);
        CHECK(a.portable.worst <= 1);
        CHECK(stats.factor_bytes > 0);
        CHECK(stats.workspace_bytes > 0);
        double peak = 0, rms = 0;
        std::size_t equal = 0, samples = 0;
        for (std::size_t p = 0; p < a.wave.probes.size(); ++p) {
            const auto& x = a.wave.probes[p].samples;
            const auto& y = b.wave.probes[p].samples;
            REQUIRE(x.size() == y.size());
            double squares = 0;
            for (std::size_t i = 0; i < x.size(); ++i) {
                const double error = std::abs(x[i] - y[i]);
                REQUIRE(error <= 1e-9 + 1e-6*std::abs(x[i]));
                squares += error*error;
                peak = std::max(peak, error);
                equal += std::memcmp(&x[i], &y[i], sizeof(x[i])) == 0;
                ++samples;
            }
            rms = std::max(rms, std::sqrt(squares/x.size()));
        }
        CHECK(rms <= .001);
        CHECK(peak <= .005);
        if (std::getenv("KR_ACCELERATE_REPORT")) {
            rusage usage{};
            REQUIRE(getrusage(RUSAGE_SELF, &usage) == 0);
            std::ostringstream log;
            log << std::setprecision(17) << "LU circuit name=" << name << " rows=" << a.rows
                << " order=" << static_cast<int>(config.order) << " scaling=" << static_cast<int>(config.scaling)
                << " peak_rss_bytes=" << usage.ru_maxrss << " factor_bytes=" << stats.factor_bytes
                << " workspace_bytes=" << stats.workspace_bytes << " fill=unavailable"
                << " symbolic_s=" << stats.symbolic_seconds << " numeric_s=" << stats.numeric_seconds
                << " combined_s=" << stats.combined_seconds << " solve_s=" << stats.solve_seconds
                << " analyses=" << stats.analyses << " factors=" << stats.factorizations
                << " solves=" << stats.solves << " residual=" << stats.worst
                << " portable_residual=" << a.portable.worst << " portable_fill=" << a.portable.fill
                << " portable_symbolic_s=" << a.portable.symbolic_seconds
                << " portable_numeric_s=" << a.portable.numeric_seconds
                << " portable_solve_s=" << a.portable.solve_seconds
                << " portable_s=" << a.seconds << " accelerate_s=" << b.seconds
                << " rms=" << rms << " peak=" << peak << " exact=" << equal << " samples=" << samples;
            for (const auto* wave : {&a.wave, &b.wave}) {
                log << "\nLU trial";
                for (const auto& probe : wave->probes)
                    for (auto v : probe.samples)
                        log << ' ' << std::bit_cast<std::uint64_t>(v.real())
                            << ' ' << std::bit_cast<std::uint64_t>(v.imag());
            }
            std::cout << log.str() << '\n';
        }
        return b;
    };

    const std::string rc = "Vin in 0 dc 1 ac 1\nR1 in out 1k\nC1 out 0 100n\n.probe out\n";
    compare("cutoff", rc + ".ac dec 100 1 1meg\n.assert bandwidth out 1590 1593");
    compare("sweep", rc + ".dc Vin 1 -1 -.5\n.assert dc_voltage out -1.01 -.99");
    const std::string amp = "V1 in 0 .1 ac 1\nRin in neg 1k\nRf out neg 10k\n"
                            "E1 raw 0 0 neg 100k\nRp raw out 1\nCp out 0 1u\n.probe out\n";
    compare("bias", amp + ".op\n.assert dc_voltage out -1.001 -.999");
    compare("gain", amp + ".ac lin 5 1 5\n.assert gain out 9.99 10.01");
    compare("phase", "V1 in 0 ac 1\nG1 0 out in 0 .1\nR1 out 0 1k\nC1 out 0 1u\n"
                     ".ac dec 60 1 1meg\n.probe out\n.assert phase_margin out 90 91");
    const auto noise = compare("noise", "V1 in 0 ac 1 white 3n\nR1 in a 1k\nEamp out 0 a 0 10\n"
                     ".noise v(out) V1 dec 50 10 10k\n.assert rms_noise out 5u 5.1u");
    const double density = 10*std::sqrt(4*1.380649e-23*300.15*1000+9e-18);
    CHECK(noise.wave.probes.front().metrics.at("spot_noise") == Approx(density).epsilon(.01));

    const std::string parts = "V1 in 0 1 ac 1 pulse(0 1 0 2n 2n 1n 6n)\n"
        "R1 in a 1m\nR2 a b .1m\nC1 b 0 1p\nE1 d 0 b 0 2\nG1 0 out b 0 .002\n"
        "L1 d out 2n\nL2 y 0 3n\nK1 L1 L2 .3\nR3 y out 10\nR4 out 0 50\n";
    compare("coils-dc", parts + ".dc V1 -1 1 .5\n.probe out b");
    compare("coils-ac", parts + ".ac lin 5 1k 1meg\n.probe out b");
    compare("coils-noise", parts + ".noise v(out) V1 lin 5 1k 1meg");
    const bool modern = spice_accelerate_support() == AccelerateSupport::lu26;
    for (auto order : {AccelerateOrder::automatic, AccelerateOrder::amd, AccelerateOrder::metis,
                       AccelerateOrder::mt_metis}) {
        if (!modern && order == AccelerateOrder::mt_metis) continue;
        for (auto scaling : {AccelerateScaling::standard, AccelerateScaling::hungarian,
                             AccelerateScaling::hungarian_and_order}) {
            if (!modern && scaling != AccelerateScaling::standard) continue;
            const auto transient = compare("coils-tran", parts + ".tran 1n 7.5n\n.probe out b", {}, {order, scaling});
            CHECK(transient.wave.axis.back() == Approx(7.5e-9));
            CHECK(transient.stats.factorizations == 3);
            CHECK(transient.stats.analyses == (scaling == AccelerateScaling::hungarian_and_order ? 3 : 2));
        }
        for (int n : {64, 1024, 4096}) {
            std::ostringstream deck;
            deck << "V1 n0 0 ac 1\n";
            for (int i = 1; i <= n; ++i)
                deck << "R" << i << " n" << i-1 << " n" << i << " 1k\nC" << i << " n" << i << " 0 1p\n";
            deck << ".probe n" << n << "\n.ac lin 3 1 30";
            const auto ladder = compare("ladder", deck.str(), {}, {order});
            CHECK(ladder.stats.analyses == 1);
            CHECK(ladder.stats.factorizations == 3);
        }
    }
    const auto file = schematic();
    const auto netlist = extract_schematic_netlist_memory(file.relative_path, {{file.relative_path, file.content}});
    SpiceOptions options;
    options.schematic = &netlist;
    options.pex = coupled_pex(true);
    const auto pex = compare("pex", "V1 IN 0 pulse(0 1 10p 200p 200p 3n 5n)\n.tran .5p 1n\n"
                            ".probe r2.1 r4.1\n.assert final_voltage r2.1 .49 .51", options);
    CHECK(pex.rows > 1024);
    CHECK(pex.stats.factorizations == 2);
    CHECK(pex.wave.probes.at(1).metrics.at("crosstalk_peak") > .01);
}
#endif

namespace {
void identical_spice(const kr::SpiceResult& actual, const kr::SpiceResult& fresh) {
    REQUIRE(actual.json == fresh.json);
    CHECK(actual.html == fresh.html);
    CHECK(actual.diagnostic == fresh.diagnostic);
    CHECK(actual.passed == fresh.passed);
    REQUIRE(actual.axis == fresh.axis);
    REQUIRE(actual.probes.size() == fresh.probes.size());
    for (std::size_t i = 0; i < fresh.probes.size(); ++i) {
        const auto& a = actual.probes[i];
        const auto& b = fresh.probes[i];
        CHECK(a.metrics == b.metrics);
        REQUIRE(a.samples.size() == b.samples.size());
        for (std::size_t j = 0; j < b.samples.size(); ++j) {
            REQUIRE(std::bit_cast<std::uint64_t>(a.samples[j].real()) ==
                    std::bit_cast<std::uint64_t>(b.samples[j].real()));
            REQUIRE(std::bit_cast<std::uint64_t>(a.samples[j].imag()) ==
                    std::bit_cast<std::uint64_t>(b.samples[j].imag()));
        }
    }
}

std::string shunt_grid(int count) {
    std::string deck;
    for (int i = 0; i < count; ++i)
        deck += "Rp" + std::to_string(i) + " n" + std::to_string(i%2000) + " 0 1k\n";
    return deck;
}
}  // namespace

TEST_CASE("Prepared AC and transient sweeps preserve addition order and full records", "[spice_sim][item639]") {
    const std::string model = "* mixed case and continuations\r\nV1 IN 0 AC 1 PULSE(0,1,0,\r\n"
        "+ 0.1 0.1 2 4)\nI1 OUT 0 2m\nI2 0 OUT 1m\nR2 in mid 5k\nC2 out 0 10m\n"
        "E1 copy 0 out 0 2\nG1 out 0 copy 0 1m\n.probe out copy in\n";
    const std::string base = "R1 in mid 1meg\nL1 mid out 2m\nC1 out 0\n+ 100u\n";
    const std::string changed = "R1 in mid 2\nL1 mid out 3\nC1 out 0\n+ 4\n";
    const kr::SpiceParameter point[]{{"C1", 4}, {"r1", 2}, {"L1", 3}};
    kr::SpiceOptions opts;
    opts.max_points = 14;
    for (const std::string analysis : {".ac lin 29 1 80", ".tran .25 7.125"}) {
        const auto expected = kr::simulate_spice(model+changed+analysis, opts);
        for (std::size_t threads : {1u, 4u, 8u}) {
            CAPTURE(analysis, threads);
            kr::PreparedSpice trial(model+base+analysis, opts, threads);
            kr::TransientRecord record;
            const bool tran = analysis.starts_with(".tran");
            identical_spice(trial.run(point, tran ? &record : nullptr), expected);
            if (tran) {
                const auto ref = kr::simulate_transient_record(model+changed+analysis, opts);
                REQUIRE(record.time_s.back() == 7.125);
                CHECK(record.time_s.size() > expected.axis.size());
                CHECK(record.volts == ref.volts);
                const kr::TransientLimits exact{{}, 0, 0, {{"in", 0, 7.125, .5, 0, 0, .25}}};
                const auto verdict = kr::transient_equivalence_check(ref, record, exact);
                INFO(verdict.json);
                REQUIRE(verdict.verdict == "pass");
                CHECK(verdict.json == kr::transient_equivalence_check(ref, ref, exact).json);
            }
            identical_spice(trial.run(), kr::simulate_spice(model+base+analysis, opts));
            identical_spice(trial.run(point), expected);
            CHECK(trial.counts().preparations == 1);
            CHECK(trial.counts().plans == 1);
            CHECK(trial.counts().solves == 3);
            CHECK(trial.counts().fallback.empty());
        }
    }
}

TEST_CASE("Prepared trials reset failed solves and reject unsupported edits", "[spice_sim][item639]") {
    const std::string deck = "I1 0 out 1\nG1 out 0 out 0 -1\nR1 out 0 2\nC1 out 0 1\n.tran 1 3.5\n.probe out";
    kr::PreparedSpice trial(deck, {}, 4);
    const auto fresh = kr::simulate_spice(deck);
    identical_spice(trial.run(), fresh);
    const kr::SpiceParameter singular[]{{"R1", 1}};
    kr::TransientRecord failed;
    failed.accepted_points = 7;
    REQUIRE_THROWS_WITH(trial.run(singular, &failed), Catch::Matchers::ContainsSubstring("Singular SPICE matrix"));
    CHECK(failed.accepted_points == 0);
    identical_spice(trial.run(), fresh);
    const kr::SpiceParameter overflow[]{{"R1", std::numeric_limits<double>::denorm_min()}};
    REQUIRE_THROWS(trial.run(overflow));
    identical_spice(trial.run(), fresh);
    const std::vector<std::vector<kr::SpiceParameter>> invalid{
        {{"R1", 3}, {"r1", 4}}, {{"C1", 0}}, {{"C1", -1}}, {{"R1", INFINITY}}, {{"R1", NAN}},
        {{"I1", 1}}, {{"G1", 1}}, {{"other", 1}}, {{"out", 1}}};
    for (const auto& changes : invalid) CHECK_THROWS(trial.run(changes));
    identical_spice(trial.run(), fresh);
    CHECK(trial.counts().solves == 6);
    CHECK(trial.counts().plans == 1);
    kr::PreparedSpice coils("L1 a 0 1\nL2 b 0 2\nK1 L1 L2 .3\nI1 0 a 1\n.tran 1 4\n.probe b");
    const kr::SpiceParameter coil[]{{"L2", 3}};
    CHECK_THROWS_WITH(coils.run(coil), "Cannot tune a coupled inductor");
    identical_spice(coils.run(), kr::simulate_spice("L1 a 0 1\nL2 b 0 2\nK1 L1 L2 .3\nI1 0 a 1\n.tran 1 4\n.probe b"));
}

TEST_CASE("The arena rejects invalid cards and keeps strict continuation diagnostics", "[spice_sim][item639]") {
    const std::string end = "\n.op\n.probe out";
    for (const std::string start : {"+ out", "* comment\n+ (X,Y)", "R1 out 0", "R1 out 0 1kk",
                                    "R1 out 0 1k extra", "R1 out 0 1\nr1 out 0 2", "R1 out 0 1\n.end",
                                    "R1 out 0 1\n+extra", "I1 out 0 +-1", "I1 out 0 pulse(1,2,3)", "X1 out 0 1"})
        CHECK_THROWS_AS(kr::PreparedSpice(start+end), std::runtime_error);
    CHECK_THROWS_WITH(kr::PreparedSpice("R1 out 0 1"+end+"\n.end extra"), "Invalid SPICE .end");
    CHECK_THROWS_WITH(kr::PreparedSpice("* comment\n+ (X,Y)"), "Unexpected continuation: +  X Y ");
    CHECK_THROWS_WITH(kr::PreparedSpice(std::string(32*1024*1024+1, ' ')), "SPICE input exceeds 32 MiB");
    CHECK_THROWS(kr::PreparedSpice("R1 out 0 1"+end, {}, 0));
    CHECK_THROWS(kr::PreparedSpice("R1 out 0 1"+end, {}, 65));
}

TEST_CASE("Sparse gather compacts cancellations with equal nonzero counts", "[spice_sim][item639][sparse_lu]") {
    const auto base = shunt_grid(1100) + "V1 in 0 ac 1\nG1 a 0 in 0 1\nG2 b 0 in 0 1\n"
        "Ra a 0 1\nRb b 0 1\n.ac lin 3 1 3\n.probe a b\n";
    const std::string left = "R1 a in 1\nR2 b in 2\n", right = "R1 a in 2\nR2 b in 1\n";
    const kr::SpiceParameter move[]{{"R1", 2}, {"R2", 1}};
    for (std::size_t threads : {1u, 4u, 8u}) {
        kr::PreparedSpice trial(base+left, {}, threads);
        identical_spice(trial.run(), kr::simulate_spice(base+left));
        identical_spice(trial.run(move), kr::simulate_spice(base+right));
        identical_spice(trial.run(), kr::simulate_spice(base+left));
        CHECK(trial.counts().plans == 1);
    }
}

TEST_CASE("A 100000 element PDN reuses one bounded stamp plan", "[spice_sim][item639][sparse_lu]") {
    const auto deck = shunt_grid(99998) + "Iload 0 n0 1\nRfeed n0 n1 1\n.tran 1 2.5\n.probe n0 n1";
    const auto fresh = kr::simulate_spice(deck);
    const auto modified = deck.substr(0, deck.find("Rfeed")) + "Rfeed n0 n1 2\n.tran 1 2.5\n.probe n0 n1";
    const auto changed = kr::simulate_spice(modified);
    const kr::SpiceParameter point[]{{"Rfeed", 2}};
    for (std::size_t threads : {1u, 4u, 8u}) {
        kr::PreparedSpice prepared(deck, {}, threads);
        identical_spice(prepared.run(), fresh);
        identical_spice(prepared.run(point), changed);
        const auto& counts = prepared.counts();
        CHECK(counts.preparations == 1);
        CHECK(counts.plans == 1);
        CHECK(counts.solves == 2);
        CHECK(counts.arena_bytes > deck.size());
        CHECK(counts.arena_bytes <= 128*1024*1024);
        CHECK(counts.stamp_bytes > 0);
        CHECK(counts.stamp_bytes <= 32*1024*1024);
    }
}

TEST_CASE("Each request owns its schematic and PEX port map", "[spice_sim][item639]") {
    const auto file = schematic();
    auto netlist = kr::extract_schematic_netlist_memory(file.relative_path, {{file.relative_path, file.content}});
    kr::SpiceOptions options;
    options.schematic = &netlist;
    options.pex = coupled_pex();
    const std::string deck = "V1 IN 0 pulse(0 1 10p 10p 10p 1n 3n)\n.tran 3p 100p\n.probe r2.1 r4.1";
    kr::PreparedSpice prepared(deck, options, 4);
    const kr::SpiceParameter point[]{{"R1", 75}};
    for (auto& part : netlist.components)
        if (part.reference == "R1") part.value = "75";
    const auto fresh = kr::simulate_spice(deck, options);
    const auto reference = kr::simulate_transient_record(deck, options);
    options.pex = ".subckt pins R1.2 R2.1\nC1 R1.2 R2.1 1p\n.ends";
    CHECK_THROWS_WITH(kr::PreparedSpice(deck, options), "PEX connectivity differs at r2.1");
    netlist.components.clear();
    kr::TransientRecord record;
    identical_spice(prepared.run(point, &record), fresh);
    CHECK(kr::transient_equivalence_check(reference, record, {}).verdict == "pass");
    CHECK(prepared.counts().plans == 1);
}

TEST_CASE("Nonlinear buffer trials report a fresh solve and keep model inputs local", "[spice_sim][item639]") {
    const std::string path = KR_SOURCE_DIR "/bench/sweeps/2026-12-26_item480-ibis/";
    auto deck = kr::read_file(path+"pair.cir");
    kr::SpiceOptions options;
    options.pex = kr::read_file(path+"line.spice");
    options.ibis = kr::read_file(path+"pair.ibs");
    kr::PreparedSpice prepared(deck, options, 8);
    REQUIRE_FALSE(prepared.counts().fallback.empty());
    CHECK(prepared.counts().plans == 0);
    const kr::SpiceParameter point[]{{"Rload", 100}};
    deck.replace(deck.find("150"), 3, "100");
    const auto expected = kr::simulate_spice(deck, options);
    options.ibis.clear();
    CHECK_THROWS(kr::PreparedSpice(deck, options));
    identical_spice(prepared.run(point), expected);
}

TEST_CASE("Prepared noise and DC sweeps reset the adjoint and source drive", "[spice_sim][item639]") {
    const std::string deck = "V1 in 0 dc 1 ac 2\nR1 in out 10\nC1 out 0 1n\nR2 out 0 30\n";
    const kr::SpiceParameter edit[]{{"R1", 20}};
    for (const std::string analysis : {".noise v(out) V1 lin 5 10 100", ".dc V1 -2 2 1\n.probe out"}) {
        auto changed = deck;
        changed.replace(changed.find("10"), 2, "20");
        kr::PreparedSpice trial(deck+analysis, {}, 4);
        identical_spice(trial.run(edit), kr::simulate_spice(changed+analysis));
        identical_spice(trial.run(), kr::simulate_spice(deck+analysis));
    }
}

TEST_CASE("Coupled history terms keep card order across opposite coils", "[spice_sim][item639]") {
    const std::string deck = "V1 in 0 pulse(0 1 0 .03 .07 1 2)\n"
        "R1 in a 3\nR2 in b 7\nR3 in c 11\nL1 a 0 2\nL2 b 0 3\nL3 c 0 5\n"
        "K13 L1 L3 -.15\nK12 L1 L2 .45\nK32 L3 L2 .2\n.tran .1 3.25\n.probe a b c";
    const auto fresh = kr::simulate_spice(deck);
    for (std::size_t workers : {1u, 4u, 8u})
        identical_spice(kr::PreparedSpice(deck, {}, workers).run(), fresh);
}
