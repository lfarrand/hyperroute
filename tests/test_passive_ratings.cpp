// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/finding_order.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"
#include "kr/passive_ratings.hpp"
#include "kr/routing_plan.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string make_passive_board_pcb(const std::vector<std::string>& nets,
                                   const std::string& footprints_sexpr) {
    std::ostringstream o;
    o << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
      << "  (general (thickness 1.6))\n"
      << "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
      << "  (net 0 \"\")\n";
    for (std::size_t i = 0; i < nets.size(); ++i) {
        o << "  (net " << (i + 1) << " \"" << nets[i] << "\")\n";
    }
    o << "  (gr_rect (start 0 0) (end 50 50) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      << footprints_sexpr
      << ")\n";
    return o.str();
}

std::string make_two_pad_fp(const std::string& lib_id,
                            const std::string& ref,
                            const std::string& val,
                            const std::string& net1,
                            const std::string& net2,
                            double x_mm,
                            double y_mm,
                            const std::string& extra_props = "",
                            const std::string& attr_extra = "") {
    std::ostringstream o;
    o << "  (footprint \"" << lib_id << "\" (layer \"F.Cu\") (at " << x_mm << " " << y_mm << ")\n"
      << "    (property \"Reference\" \"" << ref << "\" (at 0 0 0) (layer \"F.SilkS\"))\n"
      << "    (property \"Value\" \"" << val << "\" (at 0 1 0) (layer \"F.Fab\"))\n"
      << extra_props
      << "    (attr smd" << (attr_extra.empty() ? "" : (" " + attr_extra)) << ")\n"
      << "    (pad \"1\" smd rect (at -0.8 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"" << net1 << "\"))\n"
      << "    (pad \"2\" smd rect (at 0.8 0) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"" << net2 << "\"))\n"
      << "  )\n";
    return o.str();
}

PartThermalElectricalRecord make_cap_record(const std::string& val,
                                            const std::string& fp,
                                            const std::string& pkg,
                                            double rated_v,
                                            const std::string& mpn = "",
                                            std::vector<PartDcBiasPoint> dc_bias = {}) {
    PartThermalElectricalRecord rec;
    rec.key.mpn = mpn;
    rec.key.value = val;
    rec.key.footprint_name = fp;
    rec.key.package_hint = pkg;
    rec.role = PartRole::Capacitor;
    rec.provenance.provider = "manufacturer";
    rec.provenance.datasheet_ref = "Capacitor Datasheet Rev A, Table 1";
    rec.provenance.read_method = "datasheet_answer";
    rec.provenance.fetched_utc = "2026-12-25T00:00:00Z";
    rec.rated_voltage_v = {rated_v, PartValueQualification::ExactMax, "DC rated", "V"};
    if (const auto pv = parse_passive_value(val, "C1"); pv && pv->capacitance_f) {
        rec.nominal_capacitance_f = {*pv->capacitance_f, PartValueQualification::Nominal, "1 kHz", "F"};
    }
    if (!dc_bias.empty()) {
        rec.dc_bias_capacitance.points = std::move(dc_bias);
        rec.dc_bias_capacitance.qualification = PartValueQualification::TypicalOnly;
        rec.dc_bias_capacitance.source = "Manufacturer DC bias graph";
        rec.dc_bias_capacitance.conditions = "25 C, 1 kHz, 0.5 Vrms";
    }
    return rec;
}

PartThermalElectricalRecord make_res_record(const std::string& val,
                                            const std::string& fp,
                                            const std::string& pkg,
                                            double max_power_w,
                                            const std::string& mpn = "") {
    PartThermalElectricalRecord rec;
    rec.key.mpn = mpn;
    rec.key.value = val;
    rec.key.footprint_name = fp;
    rec.key.package_hint = pkg;
    rec.role = PartRole::Resistor;
    rec.provenance.provider = "manufacturer";
    rec.provenance.datasheet_ref = "Resistor Datasheet Rev B, Table 2";
    rec.provenance.read_method = "datasheet_answer";
    rec.provenance.fetched_utc = "2026-12-25T00:00:00Z";
    rec.max_power_w = {max_power_w, PartValueQualification::ExactMax, "70C ambient", "W"};
    if (const auto pv = parse_passive_value(val, "R1"); pv && pv->resistance_ohm) {
        rec.nominal_resistance_ohm = {*pv->resistance_ohm, PartValueQualification::Nominal, "nominal", "ohm"};
    }
    return rec;
}

PartThermalElectricalRecord make_ind_record(const std::string& val,
                                            const std::string& fp,
                                            const std::string& pkg,
                                            std::optional<double> max_a,
                                            std::optional<double> rms_a = std::nullopt,
                                            std::optional<double> sat_a = std::nullopt,
                                            const std::string& mpn = "") {
    PartThermalElectricalRecord rec;
    rec.key.mpn = mpn;
    rec.key.value = val;
    rec.key.footprint_name = fp;
    rec.key.package_hint = pkg;
    rec.role = PartRole::Inductor;
    rec.provenance.provider = "manufacturer";
    rec.provenance.datasheet_ref = "Inductor Datasheet Rev C, Table 3";
    rec.provenance.read_method = "datasheet_answer";
    rec.provenance.fetched_utc = "2026-12-25T00:00:00Z";
    if (max_a) rec.max_current_a = {*max_a, PartValueQualification::ExactMax, "DC max", "A"};
    if (rms_a) rec.rms_current_a = {*rms_a, PartValueQualification::ExactMax, "dT=40C", "A"};
    if (sat_a) rec.saturation_current_a = {*sat_a, PartValueQualification::ExactMax, "-30% L", "A"};
    if (const auto pv = parse_passive_value(val, "L1"); pv && pv->inductance_h) {
        rec.nominal_inductance_h = {*pv->inductance_h, PartValueQualification::Nominal, "100 kHz", "H"};
    }
    return rec;
}

const PassivePartRatingEntry* find_entry(const PassiveRatingReport& rep, const std::string& ref) {
    for (const auto& p : rep.parts) {
        if (p.reference == ref) return &p;
    }
    return nullptr;
}

std::filesystem::path make_temp_dir(const std::string& tag) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("kr_passive_ratings_test_" + tag);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

}  // namespace

TEST_CASE("passive_ratings: capacitor on each side of margin and rating exceeded", "[passive_ratings][item342]") {
    const std::string pcb_text = make_passive_board_pcb(
        {"GND", "VRAIL"},
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C1", "10uF", "VRAIL", "GND", 10, 10) +
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C2", "1uF", "VRAIL", "GND", 15, 10) +
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C3", "100nF", "VRAIL", "GND", 20, 10));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PartDataCache cache;
    // Working voltage is 5.0 V; default margin factor is 2.0 (max ratio 0.5).
    // C1: rated 10 V -> ratio 0.50 -> Pass (boundary included).
    // C2: rated 6.3 V -> ratio 0.7937 -> MarginFailed (passive_rating.voltage_margin).
    // C3: rated 4.0 V -> ratio 1.25 -> RatingExceeded (passive_rating.voltage_exceeded).
    REQUIRE(cache.put(make_cap_record("10uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 10.0)));
    REQUIRE(cache.put(make_cap_record("1uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 6.3)));
    REQUIRE(cache.put(make_cap_record("100nF", "Capacitor_SMD:C_0603_1608Metric", "0603", 4.0)));

    PassiveRatingOptions opt;
    opt.part_cache = &cache;
    opt.rail_voltages["GND"] = {0.0, "plan reference"};
    opt.rail_voltages["VRAIL"] = {5.0, "U1 buck output"};

    const PassiveRatingReport rep = audit_passive_ratings(pcb, opt);
    CHECK(rep.total_passives == 3);
    CHECK(rep.fitted_count == 3);
    CHECK(rep.passed_count == 1);
    CHECK(rep.margin_failed_count == 1);
    CHECK(rep.rating_exceeded_count == 1);
    CHECK(rep.unknown_count == 0);
    CHECK(rep.net_name_voltage_count == 0);
    CHECK_THAT(rep.assumptions, ContainsSubstring("assumption"));

    const auto* c1 = find_entry(rep, "C1");
    REQUIRE(c1 != nullptr);
    CHECK(c1->status == PassiveRatingStatus::Pass);
    CHECK_FALSE(c1->finding_code.has_value());
    REQUIRE(c1->ratio.has_value());
    CHECK(*c1->ratio == Approx(0.5));
    CHECK(c1->margin_is_assumption);

    const auto* c2 = find_entry(rep, "C2");
    REQUIRE(c2 != nullptr);
    CHECK(c2->status == PassiveRatingStatus::MarginFailed);
    REQUIRE(c2->finding_code.has_value());
    CHECK(*c2->finding_code == PassiveRatingFindingCode::VoltageMargin);
    CHECK(std::string(passive_rating_code_name(*c2->finding_code)) == "passive_rating.voltage_margin");
    REQUIRE(c2->ratio.has_value());
    CHECK(*c2->ratio == Approx(5.0 / 6.3));

    const auto* c3 = find_entry(rep, "C3");
    REQUIRE(c3 != nullptr);
    CHECK(c3->status == PassiveRatingStatus::RatingExceeded);
    REQUIRE(c3->finding_code.has_value());
    CHECK(*c3->finding_code == PassiveRatingFindingCode::VoltageExceeded);
    CHECK(std::string(passive_rating_code_name(*c3->finding_code)) == "passive_rating.voltage_exceeded");
    REQUIRE(c3->ratio.has_value());
    CHECK(*c3->ratio == Approx(1.25));

    // Configurable margin: relaxing capacitor margin to 1.2 makes C2 pass while C3 still exceeds rating.
    opt.margins.capacitor_voltage_margin = 1.2;
    opt.margins.capacitor_margin_is_default = false;
    const PassiveRatingReport relaxed = audit_passive_ratings(pcb, opt);
    CHECK(relaxed.passed_count == 2);
    CHECK(relaxed.margin_failed_count == 0);
    CHECK(relaxed.rating_exceeded_count == 1);
    CHECK_FALSE(find_entry(relaxed, "C2")->margin_is_assumption);
}

TEST_CASE("passive_ratings: part between two rails and negative rail", "[passive_ratings][item342]") {
    const std::string pcb_text = make_passive_board_pcb(
        {"GND", "VPOS", "VMID", "VNEG"},
        // C1 between +12V and +5V -> |12 - 5| = 7 V across part.
        make_two_pad_fp("Capacitor_SMD:C_0805_2012Metric", "C1", "1uF", "VPOS", "VMID", 10, 10) +
        // C2 between +12V and -12V -> |12 - (-12)| = 24 V across part.
        make_two_pad_fp("Capacitor_SMD:C_0805_2012Metric", "C2", "2.2uF", "VPOS", "VNEG", 15, 10) +
        // C3 on negative rail -12V to GND -> |-12 - 0| = 12 V across part.
        make_two_pad_fp("Capacitor_SMD:C_0805_2012Metric", "C3", "4.7uF", "VNEG", "GND", 20, 10));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PartDataCache cache;
    REQUIRE(cache.put(make_cap_record("1uF", "Capacitor_SMD:C_0805_2012Metric", "0805", 16.0)));   // 7/16 = 0.4375 -> Pass
    REQUIRE(cache.put(make_cap_record("2.2uF", "Capacitor_SMD:C_0805_2012Metric", "0805", 25.0))); // 24/25 = 0.96 -> MarginFailed
    REQUIRE(cache.put(make_cap_record("4.7uF", "Capacitor_SMD:C_0805_2012Metric", "0805", 25.0))); // 12/25 = 0.48 -> Pass

    PassiveRatingOptions opt;
    opt.part_cache = &cache;
    opt.rail_voltages["GND"] = {0.0, "reference"};
    opt.rail_voltages["VPOS"] = {12.0, "positive rail"};
    opt.rail_voltages["VMID"] = {5.0, "mid rail"};
    opt.rail_voltages["VNEG"] = {-12.0, "negative rail"};

    const PassiveRatingReport rep = audit_passive_ratings(pcb, opt);
    REQUIRE(rep.total_passives == 3);
    CHECK(rep.passed_count == 2);
    CHECK(rep.margin_failed_count == 1);

    const auto* c1 = find_entry(rep, "C1");
    REQUIRE(c1 != nullptr);
    CHECK(*c1->working_value == Approx(7.0));
    CHECK(c1->status == PassiveRatingStatus::Pass);

    const auto* c2 = find_entry(rep, "C2");
    REQUIRE(c2 != nullptr);
    CHECK(*c2->working_value == Approx(24.0));
    CHECK(c2->status == PassiveRatingStatus::MarginFailed);

    const auto* c3 = find_entry(rep, "C3");
    REQUIRE(c3 != nullptr);
    CHECK(*c3->working_value == Approx(12.0));
    CHECK(c3->status == PassiveRatingStatus::Pass);
}

TEST_CASE("passive_ratings: resistors with known current and inductors with current limits",
          "[passive_ratings][item342]") {
    const std::string pcb_text = make_passive_board_pcb(
        {"GND", "V5", "SW", "VOUT", "SIG", "SIG2"},
        // R1: 100 ohm with known current 0.02 A -> P = 0.04 W vs 0.1 W rated -> ratio 0.4 -> Pass
        make_two_pad_fp("Resistor_SMD:R_0603_1608Metric", "R1", "100", "V5", "SIG", 10, 10) +
        // R2: 10 ohm with known current 0.1 A -> P = 0.1 W vs 0.125 W rated -> ratio 0.8 -> PowerMargin
        make_two_pad_fp("Resistor_SMD:R_0603_1608Metric", "R2", "10", "V5", "SIG", 15, 10) +
        // R3: 10 ohm with known current 0.2 A -> P = 0.4 W vs 0.25 W rated -> ratio 1.6 -> PowerExceeded
        make_two_pad_fp("Resistor_SMD:R_0805_2012Metric", "R3", "10", "V5", "SIG", 20, 10) +
        // R4: 10k between V5 (5V) and GND (0V) -> Ohm's law P = 25/10000 = 0.0025 W vs 0.1 W -> Pass
        make_two_pad_fp("Resistor_SMD:R_0603_1608Metric", "R4", "10k", "V5", "GND", 25, 10) +
        // R5: 4k7 between two signal nets (SIG to SIG2) with unknown current -> Unknown
        make_two_pad_fp("Resistor_SMD:R_0603_1608Metric", "R5", "4k7", "SIG", "SIG2", 30, 10) +
        // L1: 4.7uH with current 0.8 A vs tightest limit 2.0 A (Isat 2.0, Irms 2.5) -> ratio 0.4 -> Pass
        make_two_pad_fp("Inductor_SMD:L_0805_2012Metric", "L1", "4.7uH", "SW", "VOUT", 10, 20) +
        // L2: 2.2uH with current 1.5 A vs tightest limit 2.0 A (Irms 2.0, Isat 3.0) -> ratio 0.75 -> CurrentMargin
        make_two_pad_fp("Inductor_SMD:L_0805_2012Metric", "L2", "2.2uH", "SW", "VOUT", 15, 20) +
        // L3: 1.0uH with current 2.5 A vs 2.0 A -> ratio 1.25 -> CurrentExceeded
        make_two_pad_fp("Inductor_SMD:L_0805_2012Metric", "L3", "1.0uH", "SW", "VOUT", 20, 20));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PartDataCache cache;
    REQUIRE(cache.put(make_res_record("100", "Resistor_SMD:R_0603_1608Metric", "0603", 0.1)));
    REQUIRE(cache.put(make_res_record("10", "Resistor_SMD:R_0603_1608Metric", "0603", 0.125)));
    REQUIRE(cache.put(make_res_record("10", "Resistor_SMD:R_0805_2012Metric", "0805", 0.25)));
    REQUIRE(cache.put(make_res_record("10k", "Resistor_SMD:R_0603_1608Metric", "0603", 0.1)));
    REQUIRE(cache.put(make_res_record("4k7", "Resistor_SMD:R_0603_1608Metric", "0603", 0.1)));
    REQUIRE(cache.put(make_ind_record("4.7uH", "Inductor_SMD:L_0805_2012Metric", "0805", std::nullopt, 2.5, 2.0)));
    REQUIRE(cache.put(make_ind_record("2.2uH", "Inductor_SMD:L_0805_2012Metric", "0805", std::nullopt, 2.0, 3.0)));
    REQUIRE(cache.put(make_ind_record("1.0uH", "Inductor_SMD:L_0805_2012Metric", "0805", 2.0)));

    PassiveRatingOptions opt;
    opt.part_cache = &cache;
    opt.rail_voltages["GND"] = {0.0, "reference"};
    opt.rail_voltages["V5"] = {5.0, "plan"};
    opt.part_currents["R1"] = {0.02, "load spec"};
    opt.part_currents["R2"] = {0.10, "load spec"};
    opt.part_currents["R3"] = {0.20, "load spec"};
    opt.part_currents["L1"] = {0.80, "buck Ipeak"};
    opt.part_currents["L2"] = {1.50, "buck Irms"};
    opt.part_currents["L3"] = {2.50, "buck fault"};

    const PassiveRatingReport rep = audit_passive_ratings(pcb, opt);
    CHECK(rep.total_passives == 8);
    CHECK(rep.passed_count == 3);
    CHECK(rep.margin_failed_count == 2);
    CHECK(rep.rating_exceeded_count == 2);
    CHECK(rep.unknown_count == 1);

    CHECK(find_entry(rep, "R1")->status == PassiveRatingStatus::Pass);
    CHECK(*find_entry(rep, "R1")->ratio == Approx(0.4));
    CHECK(find_entry(rep, "R2")->status == PassiveRatingStatus::MarginFailed);
    CHECK(*find_entry(rep, "R2")->finding_code == PassiveRatingFindingCode::PowerMargin);
    CHECK(find_entry(rep, "R3")->status == PassiveRatingStatus::RatingExceeded);
    CHECK(*find_entry(rep, "R3")->finding_code == PassiveRatingFindingCode::PowerExceeded);
    CHECK(find_entry(rep, "R4")->status == PassiveRatingStatus::Pass);
    CHECK(*find_entry(rep, "R4")->working_value == Approx(0.0025));
    CHECK(find_entry(rep, "R5")->status == PassiveRatingStatus::Unknown);
    CHECK(*find_entry(rep, "R5")->finding_code == PassiveRatingFindingCode::Unknown);

    const auto* l1 = find_entry(rep, "L1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->status == PassiveRatingStatus::Pass);
    CHECK(l1->rated_field == "saturation_current_a");
    CHECK(*l1->ratio == Approx(0.4));

    const auto* l2 = find_entry(rep, "L2");
    REQUIRE(l2 != nullptr);
    CHECK(l2->status == PassiveRatingStatus::MarginFailed);
    CHECK(l2->rated_field == "rms_current_a");
    CHECK(*l2->finding_code == PassiveRatingFindingCode::CurrentMargin);

    const auto* l3 = find_entry(rep, "L3");
    REQUIRE(l3 != nullptr);
    CHECK(l3->status == PassiveRatingStatus::RatingExceeded);
    CHECK(*l3->finding_code == PassiveRatingFindingCode::CurrentExceeded);
}

TEST_CASE("passive_ratings: unfitted part, missing rating, net-name note and DC bias curve",
          "[passive_ratings][item342]") {
    const std::string pcb_text = make_passive_board_pcb(
        {"GND", "+5V", "UNLABELED_NET"},
        // C1: fitted, cached with DC bias curve, uses +5V and GND from net names -> explicit notes!
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C1", "10uF", "+5V", "GND", 10, 10) +
        // C2: unfitted (DNP) even though rating is missing -> not_fitted, not unknown!
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C2", "22uF", "+5V", "GND", 15, 10, "", "dnp") +
        // C3: fitted, missing rating in cache -> unknown (never pass!)
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C3", "100nF", "+5V", "GND", 20, 10) +
        // C4: fitted, rated 10V, but UNLABELED_NET voltage unknown -> unknown (never pass!)
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C4", "4.7uF", "UNLABELED_NET", "GND", 25, 10));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PartDataCache cache;
    REQUIRE(cache.put(make_cap_record(
        "10uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 10.0, "",
        {{0.0, 10e-6}, {2.0, 8.2e-6}, {5.0, 5.1e-6}, {10.0, 2.4e-6}})));
    REQUIRE(cache.put(make_cap_record("4.7uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 10.0)));

    PassiveRatingOptions opt;
    opt.part_cache = &cache;
    // Note: no rail_voltages supplied -> +5V and GND come from net names with explicit notes.
    const PassiveRatingReport rep = audit_passive_ratings(pcb, opt);
    CHECK(rep.total_passives == 4);
    CHECK(rep.fitted_count == 3);
    CHECK(rep.not_fitted_count == 1);
    CHECK(rep.passed_count == 1);
    CHECK(rep.unknown_count == 2);
    CHECK(rep.net_name_voltage_count == 2);  // C1 and C3 resolved voltage from net names
    CHECK(rep.dc_bias_evaluated_count == 1);

    const auto* c1 = find_entry(rep, "C1");
    REQUIRE(c1 != nullptr);
    CHECK(c1->status == PassiveRatingStatus::Pass);
    CHECK(c1->inferred_from_net_name);
    REQUIRE(c1->notes.size() >= 2);
    CHECK_THAT(c1->notes[0], ContainsSubstring("comes from the net name"));
    REQUIRE(c1->effective_capacitance_f.has_value());
    CHECK(*c1->effective_capacitance_f == Approx(5.1e-6));
    REQUIRE(c1->dc_bias_retention_ratio.has_value());
    CHECK(*c1->dc_bias_retention_ratio == Approx(0.51));

    const auto* c2 = find_entry(rep, "C2");
    REQUIRE(c2 != nullptr);
    CHECK_FALSE(c2->fitted);
    CHECK(c2->status == PassiveRatingStatus::NotFitted);
    CHECK_FALSE(c2->finding_code.has_value());

    const auto* c3 = find_entry(rep, "C3");
    REQUIRE(c3 != nullptr);
    CHECK(c3->status == PassiveRatingStatus::Unknown);
    CHECK(*c3->finding_code == PassiveRatingFindingCode::Unknown);
    CHECK(std::find(c3->reasons.begin(), c3->reasons.end(), "rating_missing") != c3->reasons.end());

    const auto* c4 = find_entry(rep, "C4");
    REQUIRE(c4 != nullptr);
    CHECK(c4->status == PassiveRatingStatus::Unknown);
    CHECK(std::find(c4->reasons.begin(), c4->reasons.end(), "rail_voltage_unknown") != c4->reasons.end());

    // Disabling net-name voltages turns C1 into unknown too (never silently assumes voltage).
    opt.allow_net_name_voltages = false;
    const PassiveRatingReport strict = audit_passive_ratings(pcb, opt);
    CHECK(strict.passed_count == 0);
    CHECK(strict.unknown_count == 3);
    CHECK(strict.net_name_voltage_count == 0);
}

TEST_CASE("passive_ratings: routing plan rail_voltages and passive_margins round-trip", "[passive_ratings][item342]") {
    const std::string plan_json = R"({
      "schema_version": 1,
      "name": "passive-check-plan",
      "rail_voltages": {
        "GND": {"voltage_v": 0, "source": "reference ground"},
        "+3V3": {"voltage_v": 3.3, "source": "U1 LDO"},
        "-12V": {"voltage_v": -12.0, "source": "inverting stage"}
      },
      "passive_margins": {
        "capacitor_voltage_margin": 2.5,
        "resistor_power_margin": 2.0,
        "inductor_current_margin": 1.5
      },
      "stages": [
        {"id": "verify", "stage": "verify"}
      ]
    })";

    const PlanParseResult parsed = parse_routing_plan_json(plan_json);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan.rail_voltages.size() == 3);
    CHECK(parsed.plan.rail_voltages.at("-12V").voltage_v == Approx(-12.0));
    CHECK(parsed.plan.rail_voltages.at("+3V3").source == "U1 LDO");
    REQUIRE(parsed.plan.passive_margins.has_value());
    CHECK(*parsed.plan.passive_margins->capacitor_voltage_margin == Approx(2.5));
    CHECK(*parsed.plan.passive_margins->inductor_current_margin == Approx(1.5));

    const std::string serialized = serialize_routing_plan_json(parsed.plan);
    const PlanParseResult reparsed = parse_routing_plan_json(serialized);
    REQUIRE(reparsed.ok);
    CHECK(reparsed.plan == parsed.plan);

    // Invalid margin < 1.0 rejected.
    const std::string bad_plan = R"({
      "schema_version": 1,
      "passive_margins": {"capacitor_voltage_margin": 0.5},
      "stages": [{"id": "verify", "stage": "verify"}]
    })";
    const PlanParseResult bad = parse_routing_plan_json(bad_plan);
    CHECK_FALSE(bad.ok);
}

TEST_CASE("passive_ratings: unified audit JSON, HTML, finding order and USB-C test board",
          "[passive_ratings][item342]") {
    const std::filesystem::path usb_c_path =
        std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/protection_switch/usb_c.kicad_pcb";
    REQUIRE(std::filesystem::exists(usb_c_path));
    const KiCadPcb pcb = read_kicad_pcb_file(usb_c_path.string());

    // Populate cached ratings for part of the USB-C board's passives, leaving some uncached so
    // unknown_count > 0 is verified on the real fixture.
    PartDataCache cache;
    const auto queries = extract_board_part_queries(pcb);
    int cached_caps = 0;
    for (const auto& q : queries) {
        if (q.inferred_role == PartRole::Capacitor && q.value.find("10V") != std::string::npos) {
            PartThermalElectricalRecord rec;
            rec.key = q;
            rec.role = PartRole::Capacitor;
            rec.provenance.provider = "manufacturer";
            rec.provenance.datasheet_ref = "MLCC 10V X5R Datasheet p.1";
            rec.provenance.read_method = "datasheet_answer";
            rec.provenance.fetched_utc = "2026-12-25T00:00:00Z";
            rec.rated_voltage_v = {10.0, PartValueQualification::ExactMax, "DC rated", "V"};
            if (q.nominal_capacitance_f) {
                rec.nominal_capacitance_f = {*q.nominal_capacitance_f, PartValueQualification::Nominal, "1 kHz", "F"};
                rec.dc_bias_capacitance.points = {
                    {0.0, *q.nominal_capacitance_f},
                    {3.3, *q.nominal_capacitance_f * 0.72},
                    {5.0, *q.nominal_capacitance_f * 0.55},
                    {10.0, *q.nominal_capacitance_f * 0.28},
                };
                rec.dc_bias_capacitance.qualification = PartValueQualification::TypicalOnly;
                rec.dc_bias_capacitance.source = "MLCC DC bias chart";
                rec.dc_bias_capacitance.conditions = "25 C, 1 kHz";
            }
            REQUIRE(cache.put(rec));
            ++cached_caps;
        }
    }
    REQUIRE(cached_caps >= 1);

    UnifiedAuditOptions uopt;
    uopt.board_name = "usb_c";
    PassiveRatingOptions pr_opt;
    pr_opt.part_cache = &cache;
    pr_opt.rail_voltages["GND"] = {0.0, "USB-C reference"};
    pr_opt.rail_voltages["+3V3"] = {3.3, "system 3.3 V rail"};
    pr_opt.rail_voltages["VBUS"] = {12.0, "USB-C PD 12 V profile"};  // deliberately stresses 10 V caps on VBUS if any
    uopt.board_audit.passive_ratings = pr_opt;

    const UnifiedAuditResult ures = run_unified_board_audit(pcb, nullptr, uopt);
    REQUIRE(ures.board_audit.passive_ratings.has_value());
    const auto& pr = *ures.board_audit.passive_ratings;
    CHECK(pr.total_passives == 14);
    CHECK(pr.unknown_count > 0);
    CHECK(pr.passed_count >= 1);
    CHECK(pr.dc_bias_evaluated_count >= 1);

    const std::string json = format_unified_audit_json(ures);
    const std::string html = render_unified_audit_html(ures);
    CHECK_THAT(json, ContainsSubstring("\"passive_ratings\":"));
    CHECK_THAT(json, ContainsSubstring("\"unknown_count\":"));
    CHECK_THAT(json, ContainsSubstring("\"effective_capacitance_f\":"));
    CHECK_THAT(json, ContainsSubstring("\"passive_rating.unknown\""));
    CHECK_THAT(html, ContainsSubstring("<h2>Passive part ratings</h2>"));
    CHECK_THAT(html, ContainsSubstring("Unknown:"));

    // Finding order collects passive_rating findings cleanly.
    bool saw_passive_finding = false;
    for (const auto& row : ures.finding_order.rows) {
        if (!row.findings.empty() && row.findings.front().check == "passive_ratings") {
            saw_passive_finding = true;
            break;
        }
    }
    CHECK(saw_passive_finding);

    // CLI integration: --passive-ratings with --part-data and --passive-cap-margin.
    const std::filesystem::path dir = make_temp_dir("usb_c_cli");
    const std::filesystem::path cache_file = dir / "usb_c_parts.json";
    const std::filesystem::path audit_json_file = dir / "audit.json";
    const std::filesystem::path audit_html_file = dir / "audit.html";
    REQUIRE(cache.save_to_file(cache_file.string()));

    std::ostringstream out, err;
    const int rc = run_cli(
        {"--pcb-in", usb_c_path.string(),
         "--part-data", cache_file.string(),
         "--passive-cap-margin", "2.0",
         "--audit-json", audit_json_file.string(),
         "--report-html", audit_html_file.string()},
        out, err);
    CHECK((rc == 0 || rc == 2 || rc == 3));
    CHECK(err.str().empty());
    CHECK_THAT(out.str(), ContainsSubstring("passive_ratings_unknown="));
    CHECK(std::filesystem::exists(audit_json_file));
    CHECK(std::filesystem::exists(audit_html_file));

    // Reject invalid margin < 1.0 with exit 64.
    std::ostringstream bad_out, bad_err;
    const int bad_rc = run_cli(
        {"--pcb-in", usb_c_path.string(), "--passive-cap-margin", "0.5"},
        bad_out, bad_err);
    CHECK(bad_rc == 64);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("passive_ratings: assembly variant DNP, footprint PowerDissipation and DC bias bounds",
          "[passive_ratings][item342]") {
    const std::string pcb_text = make_passive_board_pcb(
        {"GND", "V12", "SIG"},
        // C1: 12V across cap, DC bias curve only covers 0..5V -> no extrapolation note.
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C1", "10uF", "V12", "GND", 10, 10) +
        // R1: explicit PowerDissipation = 100 mW against 0.25 W rated -> ratio 0.4 -> Pass.
        make_two_pad_fp("Resistor_SMD:R_0603_1608Metric", "R1", "1k", "V12", "SIG", 15, 10,
                        "    (property \"PowerDissipation\" \"100 mW\" (at 0 0 0) (layer \"F.Fab\"))\n") +
        // L1: current via net_currents targeting L1-1.
        make_two_pad_fp("Inductor_SMD:L_0805_2012Metric", "L1", "2.2uH", "V12", "SIG", 20, 10));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PartDataCache cache;
    REQUIRE(cache.put(make_cap_record("10uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 25.0, "",
                                      {{0.0, 10e-6}, {5.0, 6e-6}})));
    REQUIRE(cache.put(make_res_record("1k", "Resistor_SMD:R_0603_1608Metric", "0603", 0.25)));
    REQUIRE(cache.put(make_ind_record("2.2uH", "Inductor_SMD:L_0805_2012Metric", "0805", 2.0)));

    AssemblyVariantReport variant;
    for (const auto& fp : pcb.footprints) {
        AssemblyPart ap;
        ap.top_level_index = fp.top_level_index;
        ap.reference = fp.reference;
        ap.value = fp.value;
        ap.package = fp.library_id;
        ap.dnp = (fp.reference == "L1");  // Variant marks L1 as DNP.
        variant.parts.push_back(ap);
    }

    PassiveRatingOptions opt;
    opt.part_cache = &cache;
    opt.assembly_variant = &variant;
    opt.rail_voltages["GND"] = {0.0, "plan"};
    opt.rail_voltages["V12"] = {12.0, "plan"};
    NetCurrentSpec nc;
    nc.net = "V12";
    nc.from_pin = "L1-1";
    nc.to_pin = "U1-1";
    nc.current_a = 1.5;
    opt.net_currents.push_back(nc);

    const PassiveRatingReport rep = audit_passive_ratings(pcb, opt);
    CHECK(rep.total_passives == 3);
    CHECK(rep.fitted_count == 2);
    CHECK(rep.not_fitted_count == 1);
    CHECK(rep.passed_count == 2);
    CHECK(rep.dc_bias_evaluated_count == 0);

    const auto* c1 = find_entry(rep, "C1");
    REQUIRE(c1 != nullptr);
    CHECK_FALSE(c1->effective_capacitance_f.has_value());
    REQUIRE(!c1->notes.empty());
    CHECK_THAT(c1->notes.back(), ContainsSubstring("no extrapolation"));

    const auto* r1 = find_entry(rep, "R1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->status == PassiveRatingStatus::Pass);
    CHECK(r1->operating_source == "footprint_power_dissipation");
    CHECK(*r1->working_value == Approx(0.1));
    CHECK(*r1->ratio == Approx(0.4));

    const auto* l1 = find_entry(rep, "L1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->status == PassiveRatingStatus::NotFitted);
    CHECK_FALSE(l1->fitted);

    // Invalid options throw std::invalid_argument.
    PassiveRatingOptions bad_margin = opt;
    bad_margin.margins.resistor_power_margin = 0.9;
    CHECK_THROWS_AS(audit_passive_ratings(pcb, bad_margin), std::invalid_argument);
}

TEST_CASE("passive_ratings: resistor net_currents, CLI --currents-file, 0R jumper and unqualified DC bias",
          "[passive_ratings][item342]") {
    // 1. Resistors evaluated via options.net_currents and CLI --currents-file:
    //    R1: 10 ohm, 0.25 W rated, 0.8 A -> P = 6.4 W -> ratio 25.6 -> power_exceeded
    //    R2: 10 ohm, 0.25 W rated, 0.14 A -> P = 0.196 W -> ratio 0.784 -> power_margin
    //    R3: 10 ohm, 0.25 W rated, 0.10 A -> P = 0.10 W -> ratio 0.40 -> pass
    //    R4: 0R jumper, 0.25 W rated, no dc_resistance_ohm, 10 A -> unknown (resistance_unknown)
    //    R5: 0R jumper, 0.25 W rated, cached dc_resistance_ohm = 0.05 ohm, 3 A -> P = 0.45 W -> power_exceeded
    //    C1: 10uF, 10 V rated on +3V3/GND; unqualified dc_bias_capacitance rejected and never counted.
    const std::string pcb_text = make_passive_board_pcb(
        {"GND", "+3V3", "NET_A", "NET_B"},
        make_two_pad_fp("Resistor_SMD:R_0805_2012Metric", "R1", "10", "NET_A", "NET_B", 10, 10) +
        make_two_pad_fp("Resistor_SMD:R_0805_2012Metric", "R2", "10", "NET_A", "NET_B", 15, 10) +
        make_two_pad_fp("Resistor_SMD:R_0805_2012Metric", "R3", "10", "NET_A", "NET_B", 20, 10) +
        make_two_pad_fp("Resistor_SMD:R_0603_1608Metric", "R4", "0R", "NET_A", "NET_B", 25, 10) +
        make_two_pad_fp("Resistor_SMD:R_0805_2012Metric", "R5", "0R", "NET_A", "NET_B", 30, 10) +
        make_two_pad_fp("Capacitor_SMD:C_0603_1608Metric", "C1", "10uF", "+3V3", "GND", 35, 10));
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PartDataCache cache;
    REQUIRE(cache.put(make_res_record("10", "Resistor_SMD:R_0805_2012Metric", "0805", 0.25)));
    REQUIRE(cache.put(make_res_record("0R", "Resistor_SMD:R_0603_1608Metric", "0603", 0.25)));
    auto r5_rec = make_res_record("0R", "Resistor_SMD:R_0805_2012Metric", "0805", 0.25);
    r5_rec.dc_resistance_ohm = {0.05, PartValueQualification::ExactMax, "max jumper DCR", "ohm"};
    REQUIRE(cache.put(r5_rec));

    // Unqualified (Unknown) dc_bias_capacitance is rejected by cache validation; store rated C1 without DC bias.
    auto bad_cap = make_cap_record("10uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 10.0, "",
                                   {{0.0, 10e-6}, {3.3, 6.5e-6}});
    bad_cap.dc_bias_capacitance.qualification = PartValueQualification::Unknown;
    CHECK_FALSE(cache.put(bad_cap));
    REQUIRE(cache.put(make_cap_record("10uF", "Capacitor_SMD:C_0603_1608Metric", "0603", 10.0)));

    PassiveRatingOptions opt;
    opt.part_cache = &cache;
    opt.rail_voltages["GND"] = {0.0, "plan"};
    opt.rail_voltages["+3V3"] = {3.3, "plan"};
    opt.net_currents = {
        {"NET_A", 0.8, 0.0, kDefaultAmbientTC, "R1-1", "U1-1"},
        {"NET_A", 0.14, 0.0, kDefaultAmbientTC, "U1-2", "R2-2"},
        {"NET_A", 0.10, 0.0, kDefaultAmbientTC, "R3-1", "U1-3"},
        {"NET_A", 10.0, 0.0, kDefaultAmbientTC, "R4-1", "U1-4"},
        {"NET_A", 3.0, 0.0, kDefaultAmbientTC, "R5-1", "U1-5"},
    };

    const PassiveRatingReport rep = audit_passive_ratings(pcb, opt);
    CHECK(rep.total_passives == 6);
    CHECK(rep.passed_count == 2);           // R3, C1
    CHECK(rep.margin_failed_count == 1);    // R2
    CHECK(rep.rating_exceeded_count == 2);  // R1, R5
    CHECK(rep.unknown_count == 1);          // R4 (0R without dc_resistance_ohm)
    CHECK(rep.dc_bias_evaluated_count == 0);

    const auto* r1 = find_entry(rep, "R1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->status == PassiveRatingStatus::RatingExceeded);
    REQUIRE(r1->finding_code.has_value());
    CHECK(*r1->finding_code == PassiveRatingFindingCode::PowerExceeded);
    CHECK(r1->operating_source == "net_current");
    CHECK(*r1->working_value == Approx(6.4));
    CHECK(*r1->ratio == Approx(25.6));

    const auto* r2 = find_entry(rep, "R2");
    REQUIRE(r2 != nullptr);
    CHECK(r2->status == PassiveRatingStatus::MarginFailed);
    REQUIRE(r2->finding_code.has_value());
    CHECK(*r2->finding_code == PassiveRatingFindingCode::PowerMargin);
    CHECK(*r2->working_value == Approx(0.196));
    CHECK(*r2->ratio == Approx(0.784));

    const auto* r3 = find_entry(rep, "R3");
    REQUIRE(r3 != nullptr);
    CHECK(r3->status == PassiveRatingStatus::Pass);
    CHECK(*r3->working_value == Approx(0.10));
    CHECK(*r3->ratio == Approx(0.40));

    const auto* r4 = find_entry(rep, "R4");
    REQUIRE(r4 != nullptr);
    CHECK(r4->status == PassiveRatingStatus::Unknown);
    REQUIRE(r4->finding_code.has_value());
    CHECK(*r4->finding_code == PassiveRatingFindingCode::Unknown);
    CHECK(std::find(r4->reasons.begin(), r4->reasons.end(), "resistance_unknown") != r4->reasons.end());
    CHECK_FALSE(r4->working_value.has_value());

    const auto* r5 = find_entry(rep, "R5");
    REQUIRE(r5 != nullptr);
    CHECK(r5->status == PassiveRatingStatus::RatingExceeded);
    REQUIRE(r5->finding_code.has_value());
    CHECK(*r5->finding_code == PassiveRatingFindingCode::PowerExceeded);
    CHECK(*r5->resistance_ohm == Approx(0.05));
    CHECK(*r5->working_value == Approx(0.45));
    CHECK(*r5->ratio == Approx(1.8));

    const auto* c1 = find_entry(rep, "C1");
    REQUIRE(c1 != nullptr);
    CHECK_FALSE(c1->effective_capacitance_f.has_value());

    // End-to-end CLI test with --currents-file verifying R1 -> passive_rating.power_exceeded,
    // R2 -> passive_rating.power_margin, R3 -> pass, R4 -> passive_rating.unknown (resistance_unknown),
    // R5 -> passive_rating.power_exceeded.
    const std::filesystem::path dir = make_temp_dir("currents_file_cli");
    const std::filesystem::path pcb_file = dir / "board.kicad_pcb";
    const std::filesystem::path cache_file = dir / "parts.json";
    const std::filesystem::path currents_file = dir / "currents.json";
    const std::filesystem::path audit_json = dir / "audit.json";
    {
        std::ofstream pf(pcb_file, std::ios::binary);
        pf << pcb_text;
    }
    REQUIRE(cache.save_to_file(cache_file.string()));
    {
        std::ofstream cf(currents_file, std::ios::binary);
        cf << R"({"connections":[)"
           << R"({"net":"NET_A","current_a":0.8,"from":"R1-1","to":"U1-1"},)"
           << R"({"net":"NET_A","current_a":0.14,"from":"U1-2","to":"R2-2"},)"
           << R"({"net":"NET_A","current_a":0.10,"from":"R3-1","to":"U1-3"},)"
           << R"({"net":"NET_A","current_a":10.0,"from":"R4-1","to":"U1-4"},)"
           << R"({"net":"NET_A","current_a":3.0,"from":"R5-1","to":"U1-5"}]})";
    }

    std::ostringstream out, err;
    const int rc = run_cli(
        {"--pcb-in", pcb_file.string(),
         "--part-data", cache_file.string(),
         "--currents-file", currents_file.string(),
         "--passive-ratings",
         "--audit-json", audit_json.string()},
        out, err);
    CHECK((rc == 0 || rc == 2 || rc == 3));
    CHECK(err.str().empty());
    CHECK_THAT(out.str(), ContainsSubstring("passive_ratings_pass=2"));
    CHECK_THAT(out.str(), ContainsSubstring("passive_ratings_fail=1"));
    CHECK_THAT(out.str(), ContainsSubstring("passive_ratings_exceeded=2"));
    CHECK_THAT(out.str(), ContainsSubstring("passive_ratings_unknown=1"));

    std::ifstream jf(audit_json, std::ios::binary);
    std::ostringstream jss;
    jss << jf.rdbuf();
    const std::string jtext = jss.str();
    CHECK_THAT(jtext, ContainsSubstring("\"passive_rating.power_exceeded\""));
    CHECK_THAT(jtext, ContainsSubstring("\"passive_rating.power_margin\""));
    CHECK_THAT(jtext, ContainsSubstring("\"resistance_unknown\""));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
