// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/pex_extract.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <cmath>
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

std::string coupled_pex() {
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
    const auto pex = kr::extract_pex(pcb);
    REQUIRE(pex.ok);
    REQUIRE(pex.ports.size() == 4);
    REQUIRE_FALSE(pex.mutual_inductances.empty());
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

TEST_CASE("SPICE pulse includes the fall, the next period and a short final step", "[spice_sim]") {
    const auto wave = kr::simulate_spice("I1 0 x pulse(0 2m 0 2n 2n 1n 6n)\nR1 x gnd 1k\n"
                                        ".tran 1n 7.5n\n.probe x");
    REQUIRE(wave.axis.size() == 9);
    CHECK(wave.axis.back() == Approx(7.5e-9));
    const std::vector<double> expected{0, 1, 2, 2, 1, 0, 0, 1, 1.5};
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK(wave.probes[0].samples.at(i).real() == Approx(expected[i]).margin(1e-12));
}

TEST_CASE("SPICE CLI preserves inputs and produces identical reports with one or four threads", "[spice_sim]") {
    const auto dir = fs::temp_directory_path()/("spice-test-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    const auto file = schematic();
    const auto sch = (dir/file.relative_path).string(), deck = (dir/"test.cir").string();
    const auto pex = (dir/"test.spice").string(), json = (dir/"test.json").string(), html = (dir/"test.html").string();
    std::ofstream(sch, std::ios::binary) << file.content;
    std::ofstream(pex) << coupled_pex();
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
