// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "test_environment.hpp"
#include "kr/place_route_loop.hpp"

using namespace kr;

TEST_CASE("Operating power survives KiCad board I/O", "[operating_power_io]") {
    // The Python test supplies temporary copies before and after KiCad saves the board.
    const auto copy = krtest::environment("KR_POWER_BOARD");
    const auto pcb = read_kicad_pcb_file(copy.value_or(KR_SOURCE_DIR "/tests/fixtures/operating-power.kicad_pcb"));
    const auto placement = extract_placement_board(pcb);
    const auto circuit = build_infer_circuit_from_kicad_pcb(pcb);
    const auto report = infer_circuit_currents(circuit);
    const auto regions = build_infer_board_from_kicad_pcb(pcb);
    const auto native = ThermalDcBoard::from_kicad_pcb(pcb);
    PlaceRouteLoopAssumptions assumptions;
    const auto specs = merge_part_thermal_specs(pcb, placement, nullptr, &report, {}, 25, assumptions);

    // KiCad can change the footprint order. Check the exact set, including the zero-watt probe.
    using Loads = std::map<std::string, double>;
    const Loads expected{{"R1", 0.5}, {"R2", 0}, {"R3", 1.25}, {"R6", 0.375}, {"R7", 0.125}};
    auto check_loads = [](const auto& sources, const Loads& want) {
        Loads actual;
        for (const auto& part : sources) REQUIRE(actual.emplace(part.ref, part.power_w).second);
        CHECK(actual == want);
    };
    check_loads(native.heat_sources, expected);
    check_loads(specs, expected);
    for (const auto& spec : specs) CHECK(spec.power_specified);
    CHECK(std::count_if(native.pads.begin(), native.pads.end(),
                        [](const auto& pad) { return pad.ref == "R5"; }) == 2);

    // R4 has only generic fields. R5 is DNP, but its declared value must remain in the report.
    const std::map<std::string, std::vector<PowerField>> declarations{
        {"R1", {{"PowerDissipation", "500 mW", "mW", 0.5}}},
        {"R2", {{"PowerDissipation", "0 W", "W", 0}}},
        {"R3", {{"PowerDissipation", "1.25 W", "W", 1.25}}},
        {"R4", {}},
        {"R5", {{"PowerDissipation", "2 W", "W", 2}}},
        {"R6", {{"FYTA_POWER", "0.375", "", 0.375}}},
        {"R7", {{"PowerDissipation", "125000 \xC2\xB5W", "\xC2\xB5W", 0.125},
                {"FYTA_POWER", "125000uW", "uW", 0.125}}},
    };
    REQUIRE(report.ok);
    REQUIRE(assumptions.operating_power.size() == 7);
    REQUIRE(report.part_powers.size() == 7);
    REQUIRE(regions.parts.size() == 7);
    for (const auto& power : assumptions.operating_power) {
        CAPTURE(power.ref);
        const auto& ref = power.ref;
        REQUIRE(declarations.contains(ref));
        const auto* estimate = report.find_part_power(ref);
        REQUIRE(estimate);
        const auto region = std::find_if(regions.parts.begin(), regions.parts.end(),
                                         [&](const auto& part) { return part.refdes == ref; });
        REQUIRE(region != regions.parts.end());
        const auto source = ref == "R4" ? "missing" : ref == "R5" ? "dnp" : "footprint";
        std::optional<double> watts;
        if (ref != "R4") watts = ref == "R5" ? 0.0 : expected.at(ref);
        CHECK(region->power_diss_w == watts);
        for (const OperatingPower* load : {&power, &estimate->operating_power}) {
            CHECK(load->source == source);
            CHECK(load->watts == watts);
            CHECK(load->inputs.footprint.dnp == (ref == "R5"));
            const auto& fields = load->inputs.footprint.fields;
            REQUIRE(fields.size() == declarations.at(ref).size());
            for (const auto& field : declarations.at(ref)) {
                const auto it = std::find_if(fields.begin(), fields.end(),
                                             [&](const auto& f) { return f.name == field.name; });
                REQUIRE(it != fields.end());
                CHECK(it->text == field.text);
                CHECK(it->unit == field.unit);
                CHECK(it->watts == field.watts);
            }
        }
    }

    // The same rating applies to all seven parts. Only R4 can use it.
    const auto queries = extract_board_part_queries(pcb);
    REQUIRE(queries.size() == 1);
    REQUIRE(queries.front().references.size() == 7);
    PartThermalElectricalRecord record;
    record.key = queries.front();
    record.provenance.provider = "offline_test_fixture";
    record.provenance.read_method = "structured_field";
    record.provenance.fetched_utc = "2026-12-19T00:00:00Z";
    record.max_power_w = {5.0, PartValueQualification::ExactMax, "datasheet", "W"};
    PartDataCache cache;
    REQUIRE(cache.put(record));
    auto rated = expected;
    rated.emplace("R4", 5.0);
    check_loads(merge_part_thermal_specs(pcb, placement, &cache, &report, {}, 25, assumptions), rated);
    REQUIRE(assumptions.operating_power.size() == 7);
    for (const auto& power : assumptions.operating_power) {
        CAPTURE(power.ref);
        CHECK(power.inputs.rating_w == 5.0);
        CHECK(power.source == (power.ref == "R4" ? "legacy_rating" : power.ref == "R5" ? "dnp" : "footprint"));
        CHECK(power.watts == (power.ref == "R5" ? 0.0 : rated.at(power.ref)));
    }

    // An explicit zero overrides the field. A caller cannot add device heat to R5.
    CurrentInferOptions options;
    options.power_overrides = {{"R1", 0.0, std::nullopt, "off"}, {"R5", 3.0, std::nullopt, "on"}};
    const auto overridden = infer_circuit_currents(circuit, options);
    const auto changed = merge_part_thermal_specs(pcb, placement, &cache, &overridden, {}, 25, assumptions);
    REQUIRE(overridden.ok);
    REQUIRE(assumptions.operating_power.size() == 7);
    rated.at("R1") = 0.0;
    check_loads(changed, rated);
    for (const std::string ref : {"R1", "R5"}) {
        const auto& values = assumptions.operating_power;
        const auto it = std::find_if(values.begin(), values.end(), [&](const auto& p) { return p.ref == ref; });
        REQUIRE(it != values.end());
        const auto& power = *it;
        const auto* estimate = overridden.find_part_power(ref);
        REQUIRE(estimate);
        for (const OperatingPower* load : {&power, &estimate->operating_power}) {
            CHECK(load->source == (power.ref == "R1" ? "caller" : "dnp"));
            CHECK(load->watts == 0.0);
            CHECK(load->inputs.caller_w == (power.ref == "R1" ? 0.0 : 3.0));
        }
    }
}
