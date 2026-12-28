// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace {
const std::string path = KR_SOURCE_DIR "/bench/sweeps/2026-12-26_item480-ibis/";

kr::SpiceOptions options() {
    kr::SpiceOptions o;
    o.pex = kr::read_file(path + "line.spice");
    o.ibis = kr::read_file(path + "pair.ibs");
    return o;
}

std::string change(std::string text, const std::string& before, const std::string& after) {
    const auto pos = text.find(before);
    REQUIRE(pos != std::string::npos);
    return text.replace(pos, before.size(), after);
}

double crossing(const kr::SpiceResult& result, double half, bool rising) {
    const auto& samples = result.probes.back().samples;
    for (std::size_t i = 1; i < samples.size(); ++i) {
        const double a = samples[i-1].real(), b = samples[i].real();
        if (rising ? a < half && b >= half : a > half && b <= half)
            return std::lerp(result.axis[i-1], result.axis[i], (half-a)/(b-a));
    }
    throw std::runtime_error("Missing half amplitude crossing");
}
}  // namespace

TEST_CASE("IBIS receiver levels and delays agree with the independent ngspice deck", "[ibis]") {
    const auto o = options();
    std::istringstream reference(kr::read_file(path + "reference.txt"));
    reference.imbue(std::locale::classic());
    for (const auto* corner : {"typ", "min"}) {
        std::string label;
        double low{}, high{}, rise{}, fall{};
        REQUIRE(static_cast<bool>(reference >> label >> low >> high >> rise >> fall));
        REQUIRE(label == corner);
        const bool slow = label == "min";
        const double tolerance = .01*(slow ? 3 : 3.3);
        const auto deck = change(change(kr::read_file(path + "pair.cir"), "typ", label), "typ", label);
        for (int ps : {4, 2, 1}) {
            CAPTURE(corner, ps);
            const auto result = kr::simulate_spice(change(deck, "2p", std::to_string(ps)+"p"), o);
            const auto& samples = result.probes.back().samples;
            REQUIRE(samples.size() == 9000u/ps+1);
            const double first = samples.front().real(), peak = samples[4000/ps].real();
            CHECK(first == Catch::Approx(low).margin(tolerance));
            CHECK(peak == Catch::Approx(high).margin(tolerance));
            CHECK(samples.back().real() == Catch::Approx(low).margin(tolerance));
            const double half = (first+peak)/2;
            const double tr = crossing(result, half, true) - (slow ? 1.75 : 1.5)*1e-9;
            const double tf = crossing(result, half, false) - (slow ? 6.1 : 5.4)*1e-9;
            CHECK(tr == Catch::Approx(rise).epsilon(.05));
            CHECK(tf == Catch::Approx(fall).epsilon(.05));
            kr::detail::JsonValue report;
            std::string error;
            REQUIRE(kr::detail::StrictJsonParser(result.json).parse(report, error));
            const auto& ibis = report.obj_val.at("ibis").obj_val;
            CHECK(ibis.at("sha256").str_val == kr::input_sha256(o.ibis));
            const auto& pins = ibis.at("pins").arr_val;
            REQUIRE(pins.size() == 2);
            CHECK(pins[0].obj_val.at("corner").str_val == label);
            CHECK(pins[1].obj_val.at("port").str_val == "u2.2");
            CHECK(pins[1].obj_val.at("pin").str_val == "2");
            CHECK(result.html.find(kr::input_sha256(o.ibis)) != std::string::npos);
            CHECK(report.obj_val.at("convergence").obj_val.at("max_scaled_residual").num_val <= 1);
        }
    }
}

TEST_CASE("IBIS binds terminals from board extraction in either port order", "[ibis]") {
    const auto board = kr::read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (general (thickness 1.54))
      (layers (0 "F.Cu" signal) (31 "B.Cu" power))
      (setup (stackup
       (layer "F.Cu" (type "copper") (thickness 0.035))
       (layer "dielectric 1" (type "core") (thickness 1.47) (epsilon_r 4.5))
       (layer "B.Cu" (type "copper") (thickness 0.035))))
      (net 1 "DATA")
      (footprint "T:Driver" (layer "F.Cu") (at 10 10) (property "Reference" "U1")
        (pad "1" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "DATA")))
      (footprint "T:Input" (layer "F.Cu") (at 20 10) (property "Reference" "U2")
        (pad "2" smd rect (at 0 0) (size 0.3 0.3) (layers "F.Cu") (net 1 "DATA")))
      (segment (start 10 10) (end 20 10) (width 0.2) (layer "F.Cu") (net 1))))");
    auto line = kr::extract_pex(board);
    REQUIRE(line.ok);
    REQUIRE(line.ports.size() == 2);
    auto o = options();
    const auto deck = kr::read_file(path+"pair.cir");
    o.pex = kr::format_pex_spice_subckt(line);
    const auto wave = kr::simulate_spice(deck, o);
    CHECK(wave.probes.back().samples.at(2000).real() > 2);
    std::swap(line.ports[0], line.ports[1]);
    o.pex = kr::format_pex_spice_subckt(line);
    CHECK(kr::simulate_spice(deck, o).probes.back().samples == wave.probes.back().samples);
}

TEST_CASE("IBIS rejects ambiguous and unsupported data before a waveform", "[ibis]") {
    auto o = options();
    const auto deck = kr::read_file(path + "pair.cir");
    const auto reversed = change(change(deck, "U1.1", "other"), "U2.2", "U1.1");
    CHECK_THROWS_WITH(kr::simulate_spice(change(reversed, "other", "U2.2"), o),
                      Catch::Matchers::ContainsSubstring("Pin does not match"));
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"U1.1", "U3.1"}, {"Pair", "Other"}, {"Driver", "Receiver"}, {"typ", "fast"},
             {"Driver typ", "Driver"}, {"1n 3n 10n", "1n 3n 4n"}, {"1n 3n 10n", ""},
             {"U1.1", "U1<.1"}, {".tran 2p 9n", ".op"}, {".end", ".ibis U2.2 Pair 2 Receiver typ"}}) {
        CAPTURE(from, to);
        CHECK_THROWS_AS(kr::simulate_spice(change(deck, from, to), o), std::runtime_error);
    }
    const auto original = o.ibis;
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"[End]", "[External Model]\nLanguage SPICE\n[End]"},
             {"[Ramp]", "[Falling Waveform]"}, {"[End]", "[End]\n.control"},
             {"[End]", ""}, {"1 50m", "0 50m"}, {"3.3V", "NA"}, {"1.98/600p", "1.98"},
             {"1.98/600p", "1.98/0"}, {"Output", "I/O"}, {"Non-Inverting", "Inverting"},
             {"[Pullup]", "[Pulldown]"}, {"C_pkg 1pF", "C_pkg -1pF"}, {"1nH", "1pF"},
             {"4 110m", "2 110m"}, {"[Model] Driver", "[Model] Mystery"}}) {
        CAPTURE(from, to);
        o.ibis = change(original, from, to);
        CHECK_THROWS_AS(kr::simulate_spice(deck, o), std::runtime_error);
    }
    o.ibis = original;
    o.ibis.erase(original.find("[Pullup]"), original.find("[Ramp]")-original.find("[Pullup]"));
    CHECK_THROWS_WITH(kr::simulate_spice(deck, o), Catch::Matchers::ContainsSubstring("short [pullup]"));
    o.ibis = original;
    CHECK_THROWS_AS(kr::simulate_spice(".tran 2p 9n\n.probe U1.1", o), std::runtime_error);
    o.engine = "ngspice";
    CHECK_THROWS_AS(kr::simulate_spice(deck, o), std::runtime_error);
    o.engine = "native";
    o.ibis.clear();
    CHECK_THROWS_AS(kr::simulate_spice(deck, o), std::runtime_error);
}

TEST_CASE("IBIS reports non-convergence and a voltage outside a table", "[ibis]") {
    auto o = options();
    o.pex = ".subckt line U1.1\nC1 U1.1 0 1p\n.ends line";
    const std::string deck = ".ibis U1.1 Pair 1 Driver typ 1n 3n 10n\n.tran 1p 10p\n.probe U1.1";
    CHECK_THROWS_WITH(kr::simulate_spice("V1 U1.1 0 12\n"+deck, o),
                      Catch::Matchers::ContainsSubstring("outside the I/V table"));
    // At DC the two tangents alternately predict +1 V and -1 V.
    o.ibis = change(o.ibis, "-4 -200m", "-4 -5m");
    o.ibis = change(o.ibis, "0 0 0 0", "0 -1m 0 0");
    o.ibis = change(o.ibis, "1 50m", "2 -3m");
    CHECK_THROWS_WITH(kr::simulate_spice(deck, o), "IBIS did not converge at sample 0");
}

TEST_CASE("IBIS applies each pin override once and accepts zero package values", "[ibis]") {
    auto o = options();
    o.pex = ".subckt line U2.2\nR1 U2.2 0 1000\n.ends line";
    const std::string deck = ".ibis U2.2 Pair 2 Receiver max\n.tran 1p 5p\n.probe U2.2 die:U2.2";
    const auto baseline = kr::simulate_spice(deck, o);
    o.ibis = change(o.ibis, "R_pkg 1 2 1", "R_pkg 1 2 500");
    CHECK(kr::simulate_spice(deck, o).probes.back().samples == baseline.probes.back().samples);
    o.ibis = change(o.ibis, "3 1.5nH 2pF", "0 0 0");
    const auto direct = kr::simulate_spice(deck, o);
    CHECK(direct.probes.front().samples == direct.probes.back().samples);
    // Two 1 kohm paths to ground and a 2 kohm path to the 3.6 V supply.
    CHECK(direct.probes.back().samples.front().real() == Catch::Approx(.72));
}

TEST_CASE("IBIS CLI protects the local file and records its exact bytes", "[ibis]") {
    std::ostringstream out, err;
    std::vector<std::string> args{"--spice", path+"pair.cir", "--spice-pex", path+"line.spice",
                                  "--spice-ibis", path+"pair.ibs"};
    REQUIRE(kr::run_cli(args, out, err) == 0);
    CHECK(out.str() == kr::simulate_spice(kr::read_file(path+"pair.cir"), options()).json);
    args.insert(args.end(), {"--report", path+"pair.ibs"});
    CHECK(kr::run_cli(args, out, err) == kr::kExitUsage);
}
