// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/capacitor_aging_audit.hpp"
#include "kr/cli.hpp"
#include "kr/pdn_impedance.hpp"
#include "fixtures.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

namespace {
using namespace kr;

// Note 68. Use the same controller and effective inductance as the solver test.
const std::string model = R"({
    "can":"C1","mlcc":"C2","input_v":12,"hz":500000,"inductor_h":1.013e-5,
    "series_ohm":0.075,"load_a":1,"rise_s":1e-6,"gain_per_ohm_s":1.13e6,
    "zero_s":3.82242e-5,"pole_s":1.53660329588e-5,"slope_a_per_s":35000,"step_phase":0.04,
    "can_esr_ohm":0.117,"can_esl_h":1e-8,"mlcc_esr_ohm":0.00212,"mlcc_esl_h":4e-10,
    "bias_fraction":0.624,"percent_per_decade":5,"test_v_rms":1,
    "ripple_limit_v":0.025,"droop_limit_v":0.15})";

std::string board() {
    std::ostringstream s;
    s << R"((kicad_pcb (version 20260206) (generator "test")
    (general (thickness 1.6))
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
    (net 0 "") (net 1 "+5V") (net 2 "GND")
    (gr_rect (start 0 0) (end 50 40) (stroke (width 0.1)) (layer "Edge.Cuts"))
    (property "hyperroute.aging.+5V" )" << std::quoted(model) << R"()
    (footprint "Capacitor_THT:CP_Radial" (layer "F.Cu") (at 10 10)
      (property "Reference" "C1") (property "Value" "220u")
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V"))
      (pad "2" smd rect (at 3 0) (size 1 1) (layers "F.Cu") (net 2 "GND")))
    (footprint "Capacitor_SMD:C_0805" (layer "F.Cu") (at 20 10)
      (property "Reference" "C2") (property "Value" "10u")
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "+5V"))
      (pad "2" smd rect (at 3 0) (size 1 1) (layers "F.Cu") (net 2 "GND")))))";
    return s.str();
}

TEST_CASE("The CLI reports aging breaches only at the affected corners", "[799][aging-cli]") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("hr799-rail-" + std::to_string(std::random_device{}()));
    REQUIRE(std::filesystem::create_directory(dir));
    const auto pcb = dir / "buck.kicad_pcb";
    const auto json = dir / "audit.json";
    std::ofstream(pcb, std::ios::binary) << board();
    const auto run = [&](std::string years) {
        std::ostringstream out, err;
        const int rc = run_cli({"--pcb-in", pcb.string(), "--pdn-target", "+5V=5:0.01:1",
                                "--audit-json", json.string(), "--aging-years", years}, out, err);
        INFO(err.str());
        REQUIRE((rc == 0 || rc == 2 || rc == 3));
        return out.str();
    };
    const auto text = run("10");
    INFO(text);
    CHECK(text == run("10"));
    CHECK(text.find("Nominal ripple=14.3 mV droop=99 mV") != std::string::npos);
    CHECK(text.find("Day-1 DC-Biased ripple=23.0 mV droop=114 mV") != std::string::npos);
    CHECK(text.find("Year-10 Aged ripple=27.1 mV droop=182 mV") != std::string::npos);
    for (const auto* warning : {"ripple breach", "droop breach", "pair impedance breach"}) {
        const auto pos = text.find(warning);
        CHECK(pos != std::string::npos);
        CHECK(pos > text.find("Year-10 Aged"));
    }
    CHECK(text.find("pair margin=-9.19 mOhm") != std::string::npos);
    CHECK(text.find("PDN margin=") != std::string::npos);
    CHECK(text.find("PDN impedance breach") != std::string::npos);
    CHECK(text.find("small-signal") != std::string::npos);
    CHECK(text.find("1 Vrms") != std::string::npos);
    std::ostringstream bytes;
    bytes << std::ifstream(json).rdbuf();
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(bytes.str()).parse(parsed, error));
    CHECK(bytes.str().find("Year-10 Aged ripple=27.1 mV") != std::string::npos);
    CHECK(run("1").find("MLCC=5.53 uF") != std::string::npos);

    // Check the same circuit after the router writes the copper.
    krtest::BoardSpec spec;
    spec.w = 50000;
    spec.h = 40000;
    spec.extra_library = "(image CAP (pin Rect[T]Pad_800x1000_um 1 0 0) (pin Rect[T]Pad_800x1000_um 2 3000 0))";
    spec.comps = {{"CAP", "C1", 10000, 30000}, {"CAP", "C2", 20000, 30000}};
    spec.nets = {{"+5V", {"C1-1", "C2-1"}}, {"GND", {"C1-2", "C2-2"}}};
    const auto dsn = dir / "buck.dsn";
    std::ofstream(dsn, std::ios::binary) << krtest::make_dsn(spec);
    std::ostringstream routed, err;
    const int rc = run_cli({"--input", dsn.string(), "--output", (dir / "buck.ses").string(),
                            "--pcb-in", pcb.string(), "--pcb-out", (dir / "routed.kicad_pcb").string(),
                            "--pdn-target", "+5V=5:0.01:1", "--aging-years", "10"}, routed, err);
    INFO(err.str());
    CHECK((rc == 0 || rc == 2 || rc == 3));
    CHECK(routed.str().find("Year-10 Aged ripple=27.1 mV") != std::string::npos);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Reject an invalid or repeated aging horizon", "[799][aging-cli]") {
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"--aging-years"}, {"--aging-years", "0"}, {"--aging-years", "-1"},
             {"--aging-years", "2.5"}, {"--aging-years", "10x"}, {"--aging-years", "nan"},
             {"--aging-years", "4294967296"}, {"--aging-years", "1", "--aging-years", "2"}}) {
        std::ostringstream out, err;
        CHECK(run_cli(args, out, err) != 0);
        CHECK(err.str().find("--aging-years") != std::string::npos);
    }
}

TEST_CASE("A rail needs a complete model and a fitted capacitor pair", "[799]") {
    auto pcb = read_kicad_pcb(board());
    auto missing = audit_pdn_impedance(pcb);
    REQUIRE_THROWS_AS(audit_capacitor_aging(pcb, missing, 10), std::invalid_argument);
    PdnImpedanceOptions options;
    options.rail_targets.push_back(parse_pdn_target_spec("+5V=5:0.01:1"));
    auto pdn = audit_pdn_impedance(pcb, options);
    REQUIRE(pdn.rails.size() == 1);
    auto& rail = pdn.rails.front();
    REQUIRE(rail.capacitors.size() == 2);
    const auto reject = [&] { REQUIRE_THROWS_AS(audit_capacitor_aging(pcb, pdn, 10), std::invalid_argument); };
    for (const std::string bad : {"{", "{}", R"({"can":2})", R"({"can":"C3","mlcc":"C2"})",
                                  R"({"can":"C2","mlcc":"C2"})"}) {
        pcb.properties.front().value = bad;
        reject();
    }
    auto& value = pcb.properties.front().value;
    value = model;
    value.replace(value.find("\"hz\""), 4, "\"frequency\"");
    reject();
    value = model.substr(0, model.size() - 1) + R"(,"extra":1})";
    reject();
    value = model;
    value.replace(value.find("500000"), 6, "-1");
    reject();
    value = model;
    value.erase(value.find("\"can_esr_ohm\""), value.find("\"percent_per_decade\"") - value.find("\"can_esr_ohm\""));
    reject();
    rail.capacitors[1].dc_bias_retention_ratio = .624;
    value.replace(value.find("\"test_v_rms\":1"), 14, "\"test_v_rms\":0.01");
    const auto text = audit_capacitor_aging(pcb, pdn, 10);
    CHECK(text.find("MLCC=5.22 uF") != std::string::npos);
    CHECK(text.find("small-signal") == std::string::npos);
    value = model;
    ++rail.skipped_unknown_capacitor_count;
    reject();
    --rail.skipped_unknown_capacitor_count;
    const auto initial_notes = rail.notes;
    const auto before = format_pdn_impedance_json(pdn);
    const auto first = audit_capacitor_aging(pcb, pdn, 10);
    CHECK(audit_capacitor_aging(pcb, pdn, 10) == first);
    rail.notes = initial_notes;
    CHECK(format_pdn_impedance_json(pdn) == before);
    rail.pins.clear();
    reject();
    pcb.properties.push_back(pcb.properties.front());
    reject();
    pcb.properties.resize(1);
    pcb.properties.front().key = "hyperroute.aging.absent";
    reject();
    pcb.properties.clear();
    reject();
}

TEST_CASE("Pulse duration changes the choice of storage", "[799]") {
    using enum StorageKind;
    const PulseStorage parts[] = {
        {Mlcc, {12.9e-6, .0025, .4e-9}, 2, 1, 25},
        {Polymer, {100e-6, .04, 1e-9}, 2, 1, 6.3},
        {Electrolytic, {220e-6, .26, 10e-9}, 2, 1, 16},
        {Supercap, {1, .15, 5e-9}, 2, 1, 2.7},
        {Lic, {30, .43, 5e-9}, 2, 2.2, 3.8}};
    const double times[] = {1e-7, 2e-6, 1e-3, 1., 20.};
    const auto rows = screen_pulse_holdup(parts, 2.7, 1., 1e-7, times);
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].least_drop == Mlcc);
    CHECK(rows[1].least_drop == Polymer);
    CHECK(rows[2].least_drop == Supercap);
    CHECK(rows[3].least_drop == Lic);
    CHECK_FALSE(rows[4].least_drop);
    CHECK(rows[1].results.at(2).kind == Electrolytic);
    CHECK(rows[1].results.at(2).sufficient);
    CHECK_FALSE(rows[2].results.at(2).sufficient);
    CHECK_THROWS_AS(screen_pulse_holdup(parts, 3.3, 1., 1e-7, times), std::invalid_argument);
}
}  // namespace
