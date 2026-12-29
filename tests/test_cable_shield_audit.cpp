// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cable_shield_audit.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using Bond = ShieldBond;
using Status = ShieldStatus;
using Engine = CableShieldAuditEngine;

ShieldEnd end_spec(Bond bond, const std::string& point) {
    ShieldEnd end;
    end.required = end.observed = bond;
    end.permitted_endpoint = end.endpoint = point;
    if (bond == Bond::HybridRC) end.rc = ShieldRC{1e6, 4.7, 1000};
    if (bond == Bond::PigtailToPin) end.pigtail_mm = 10;
    return end;
}

CableShieldModel fixture() {
    CableShieldModel cable;
    cable.cable = "W1";
    cable.construction = ShieldConstruction::S_UTP;
    cable.conductors = {{"P+", "pair-1"}, {"P-", "pair-1"}};
    cable.use = ShieldUse::General;
    cable.length_mm = 1000;
    cable.f_max_hz = 100e6;
    cable.emi = {"industrial", 85, 10};
    auto& group = cable.groups["outer"];
    group.conductors = {"P+", "P-"};
    group.end_mm = 1000;
    group.material = ShieldMaterial::Braid;
    group.braid_coverage_pct = 85;
    group.end_a = end_spec(Bond::Clamp360, "J1.shell");
    group.end_b = end_spec(Bond::DirectChassis, "J2.shell");
    return cable;
}

bool has(const ShieldAssessment& assessment, const std::string& code, const std::string& location = {}) {
    return std::any_of(assessment.findings.begin(), assessment.findings.end(), [&](const ShieldFinding& f) {
        return f.code == code && f.location == location;
    });
}

ShieldGroupResult outer(const CableShieldModel& cable) {
    return Engine::audit(cable).groups.at("outer");
}

detail::JsonValue parsed(const std::string& text) {
    detail::JsonValue result;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(result, error));
    return result;
}

TEST_CASE("Both shield ends must bond at RF, including electrically short cables", "[item692]") {
    auto cable = fixture();
    auto& group = cable.groups.at("outer");
    CHECK(Engine::audit(cable).status == Status::Pass);
    group.end_b = end_spec(Bond::Floating, "");
    const auto single = Engine::audit(cable);
    REQUIRE(single.lambda_over_20_mm);
    CHECK(*single.lambda_over_20_mm == Catch::Approx(149.896229));
    CHECK(single.status == Status::Fail);
    CHECK(has(single.groups.at("outer"), "single_ended_over_lambda_20"));
    group.end_a = group.end_b;
    CHECK(has(outer(cable), "floating_shield"));
    group.end_a = end_spec(Bond::Clamp360, "J1.shell");
    cable.f_max_hz = 1e6;
    CHECK(has(outer(cable), "hf_chassis_bonds_required"));
    CHECK_FALSE(has(outer(cable), "single_ended_over_lambda_20"));
    cable.f_max_hz = 999999;
    CHECK(Engine::audit(cable).status == Status::Pass);
    cable.use = ShieldUse::MotorDrive;
    CHECK(has(outer(cable), "hf_chassis_bonds_required"));
    cable.use = ShieldUse::HighSpeed;
    CHECK(has(outer(cable), "hf_chassis_bonds_required"));
    group.end_b = end_spec(Bond::SignalGround, "J2.3");
    CHECK(has(outer(cable), "hf_chassis_bonds_required"));
}

TEST_CASE("The wavelength test uses propagation speed and a strict length boundary", "[item692]") {
    auto cable = fixture();
    cable.f_max_hz = 500000;
    cable.velocity_factor = 0.7;
    cable.groups.at("outer").end_b = end_spec(Bond::Floating, "");
    cable.length_mm = *Engine::audit(cable).lambda_over_20_mm;
    CHECK(Engine::audit(cable).status == Status::Pass);
    cable.length_mm += 0.001;
    CHECK(has(outer(cable), "single_ended_over_lambda_20"));
    cable.velocity_factor = 1.1;
    CHECK(Engine::audit(cable).status == Status::Unassessed);
}

TEST_CASE("A specified hybrid may replace one chassis bond on either side", "[item692]") {
    auto cable = fixture();
    auto& group = cable.groups.at("outer");
    group.end_b = end_spec(Bond::HybridRC, "J2.shell");
    CHECK(Engine::audit(cable).status == Status::Pass);
    std::swap(group.end_a, group.end_b);
    CHECK(Engine::audit(cable).status == Status::Pass);
    group.end_a.rc->capacitance_nf = 1e-8;
    CHECK(has(outer(cable), "hybrid_not_capacitive_at_f_max", "A"));
    group.end_a.rc->voltage_rating_v = 0;
    CHECK(Engine::audit(cable).status == Status::Unassessed);
    group.end_a.rc.reset();
    CHECK(has(outer(cable), "incomplete_rc", "A"));
    group.end_a = group.end_b = end_spec(Bond::HybridRC, "shell");
    CHECK(has(outer(cable), "hf_chassis_bonds_required"));
}

TEST_CASE("Drain and pigtail inspection is independent of signal continuity", "[item692]") {
    auto cable = fixture();
    auto& group = cable.groups.at("outer");
    group.end_a = end_spec(Bond::PigtailToPin, "J1.5");
    group.drain = ShieldDrain{"D1", 24, 1020, true};
    const auto at_limit = outer(cable);
    REQUIRE(at_limit.end_a.pigtail_nh);
    REQUIRE(at_limit.end_a.added_impedance_ohm);
    CHECK(*at_limit.end_a.pigtail_nh == Catch::Approx(9));
    CHECK(*at_limit.end_a.added_impedance_ohm == Catch::Approx(5.65486677646));
    CHECK_FALSE(has(at_limit, "excessive_pigtail", "A"));
    CHECK(has(at_limit, "hf_chassis_bonds_required"));
    group.end_a.pigtail_mm.reset();
    CHECK(Engine::audit(cable).status == Status::Unassessed);
    CHECK(has(outer(cable), "unspecified_pigtail_length", "A"));
    group.end_a.pigtail_mm = 10.01;
    CHECK(has(outer(cable), "excessive_pigtail", "A"));
    cable.emi.max_pigtail_mm.reset();
    CHECK(has(outer(cable), "unspecified_pigtail_limit", "A"));
    cable.f_max_hz = 1000;
    group.end_b = end_spec(Bond::Floating, "");
    CHECK(Engine::audit(cable).status == Status::Pass);
    group.end_a.endpoint = "J1.6";
    CHECK(has(outer(cable), "wrong_endpoint", "A"));
    group.end_a.endpoint = "J1.5";
    group.end_a.pigtail_mm.reset();
    CHECK(Engine::audit(cable).status == Status::Unassessed);
    CHECK_FALSE(outer(cable).end_a.added_impedance_ohm);
    group.end_a.pigtail_mm = 10;
    group.drain->length_mm = 9;
    CHECK(has(outer(cable), "drain_shorter_than_pigtails"));
    group.drain->length_mm = 1020;
    group.drain->installed.reset();
    CHECK(has(outer(cable), "incomplete_drain"));
    group.drain->installed = false;
    CHECK(has(outer(cable), "missing_drain"));
    group.drain->wire = "P+";
    CHECK(has(outer(cable), "drain_is_signal_wire"));
    group.drain.reset();
    CHECK(has(outer(cable), "missing_drain"));
    group.end_a = end_spec(Bond::Clamp360, "J1.shell");
    CHECK(Engine::audit(cable).status == Status::Pass);
    CHECK_FALSE(outer(cable).end_a.pigtail_nh);
}

TEST_CASE("Precision shields require exactly one DC reference", "[item692]") {
    auto cable = fixture();
    cable.use = ShieldUse::PrecisionAnalog;
    cable.f_max_hz = 20000;
    auto& group = cable.groups.at("outer");
    group.end_a = end_spec(Bond::SignalGround, "J1.4");
    CHECK(has(outer(cable), "dc_ground_loop"));
    group.end_b = end_spec(Bond::Floating, "");
    CHECK(Engine::audit(cable).status == Status::Pass);
    group.end_b.observed = Bond::DirectChassis;
    group.end_b.endpoint = "J2.shell";
    const auto extra = outer(cable);
    CHECK(has(extra, "wrong_bond", "B"));
    CHECK(has(extra, "dc_ground_loop"));
    group.end_b = end_spec(Bond::HybridRC, "J2.shell");
    CHECK(Engine::audit(cable).status == Status::Pass);
    group.end_a = end_spec(Bond::Floating, "");
    CHECK(has(outer(cable), "no_dc_reference"));
}

TEST_CASE("Shell swaps, stray contacts and unspecified terminations cannot pass", "[item692]") {
    auto cable = fixture();
    auto& group = cable.groups.at("outer");
    std::swap(group.end_a.endpoint, group.end_b.endpoint);
    const auto swapped = outer(cable);
    CHECK(has(swapped, "wrong_endpoint", "A"));
    CHECK(has(swapped, "wrong_endpoint", "B"));
    std::swap(group.end_a.endpoint, group.end_b.endpoint);
    group.end_a.required = Bond::Unspecified;
    CHECK(Engine::audit(cable).status == Status::Unassessed);
    group.end_a.required = Bond::Clamp360;
    group.end_b.observed = Bond::Unspecified;
    CHECK(Engine::audit(cable).status == Status::Unassessed);
    group.end_b = end_spec(Bond::DirectChassis, "");
    CHECK(has(outer(cable), "unspecified_destination", "B"));
    CHECK(has(outer(cable), "unspecified_endpoint", "B"));
    group.end_b = end_spec(Bond::Floating, "J2.3");
    CHECK(has(outer(cable), "unexpected_connection", "B"));
    CHECK(has(outer(cable), "floating_policy_has_destination", "B"));
}

TEST_CASE("Inline and bulkhead pin assignments require independent continuity evidence", "[item692]") {
    auto cable = fixture();
    cable.use = ShieldUse::PrecisionAnalog;
    cable.f_max_hz = 1000;
    auto& group = cable.groups.at("outer");
    group.end_b = end_spec(Bond::Floating, "");
    group.junctions["splice"] = {"D", "D", ShieldNet::Shield, ShieldNet::Shield, true};
    auto& joint = group.junctions["bulkhead"];
    joint = {"7", "7", ShieldNet::Shield, ShieldNet::Shield, true};
    CHECK(Engine::audit(cable).status == Status::Pass);
    joint.continuous = false;
    joint.observed_pin.clear();
    const auto broken = outer(cable);
    CHECK(has(broken, "broken_shield", "bulkhead"));
    CHECK(has(broken, "unassigned_shield_pin", "bulkhead"));
    joint.observed_pin = "8";
    joint.observed_net = ShieldNet::Active;
    CHECK(has(outer(cable), "wrong_shield_pin", "bulkhead"));
    CHECK(has(outer(cable), "active_signal_on_shield", "bulkhead"));
    joint = {"7", "7", ShieldNet::Shield, ShieldNet::Chassis, true};
    CHECK(has(outer(cable), "unexpected_junction_bond", "bulkhead"));
    CHECK(has(outer(cable), "dc_ground_loop"));
    joint = {"7", "7", ShieldNet::SignalGround, ShieldNet::SignalGround, true};
    group.end_a = end_spec(Bond::Floating, "");
    CHECK(Engine::audit(cable).status == Status::Pass);
    joint.continuous.reset();
    CHECK(Engine::audit(cable).status == Status::Unassessed);
    joint.permitted_net = joint.observed_net = ShieldNet::Unspecified;
    CHECK(has(outer(cable), "unspecified_junction_policy", "bulkhead"));
    CHECK(has(outer(cable), "junction_net_unknown", "bulkhead"));
}

TEST_CASE("Each named construction checks the declared physical layers and wire sets", "[item692]") {
    auto cable = fixture();
    auto& group = cable.groups.at("outer");
    cable.construction = ShieldConstruction::F_UTP;
    CHECK(has(outer(cable), "wrong_shield_material"));
    group.material = ShieldMaterial::Foil;
    group.braid_coverage_pct.reset();
    CHECK(Engine::audit(cable).status == Status::Pass);
    cable.construction = ShieldConstruction::S_FTP;
    auto& pair = cable.groups["foil1"];
    pair = group;
    pair.layer = ShieldLayer::TwistedPair;
    group.material = ShieldMaterial::Braid;
    group.braid_coverage_pct = 90;
    cable.conductors["Q+"] = cable.conductors["Q-"] = "pair-2";
    group.conductors.insert({"Q+", "Q-"});
    CHECK(has(Engine::audit(cable), "construction_mismatch"));
    auto& other = cable.groups["foil2"];
    other = pair;
    CHECK(has(Engine::audit(cable).groups.at("foil2"), "duplicate_pair_shield"));
    other.conductors = {"Q+", "Q-"};
    CHECK(Engine::audit(cable).status == Status::Pass);
    other.conductors = {"Q+", "P-"};
    CHECK(has(Engine::audit(cable).groups.at("foil2"), "wrong_pair_members"));
    group.conductors.erase("P+");
    CHECK(has(outer(cable), "wrong_shield_members"));
    cable.conductors.erase("P-");
    CHECK(has(Engine::audit(cable), "invalid_twisted_pair", "pair-1"));

    cable = fixture();
    cable.construction = ShieldConstruction::DoubleBraidCoax;
    cable.conductors = {{"core", ""}};
    cable.groups.at("outer").conductors = {"core"};
    CHECK(has(Engine::audit(cable), "construction_mismatch"));
    auto& inner = cable.groups["inner"];
    inner = cable.groups.at("outer");
    inner.layer = ShieldLayer::CoaxInner;
    CHECK(Engine::audit(cable).status == Status::Pass);
    cable.conductors["extra"] = "";
    CHECK(has(Engine::audit(cable), "construction_mismatch"));
    cable.conductors.erase("extra");
    inner.braid_coverage_pct = 84.99;
    CHECK(Engine::audit(cable).status == Status::Fail);
    CHECK(has(Engine::audit(cable).groups.at("inner"), "insufficient_braid_coverage"));
    cable.construction = ShieldConstruction::Custom;
    inner.material = ShieldMaterial::Spiral;
    inner.braid_coverage_pct.reset();
    inner.start_mm = 10;
    inner.end_mm = 990;
    CHECK(Engine::audit(cable).status == Status::Pass);
}

TEST_CASE("Missing limits and unusable measurements cannot produce a clean screen", "[item692]") {
    auto cable = fixture();
    auto& group = cable.groups.at("outer");
    const auto empty = Engine::audit({});
    CHECK(empty.status == Status::Unassessed);
    CHECK(has(empty, "incomplete_topology"));
    cable.emi.min_braid_coverage_pct = 0;
    CHECK(outer(cable).status == Status::Unassessed);
    cable.emi.min_braid_coverage_pct = 90;
    group.braid_coverage_pct.reset();
    CHECK(has(outer(cable), "invalid_braid_data"));
    group.braid_coverage_pct = 101;
    CHECK(outer(cable).status == Status::Unassessed);
    group.material = ShieldMaterial::Unspecified;
    CHECK(has(outer(cable), "unspecified_material"));
    group.end_mm = 1001;
    CHECK(has(outer(cable), "invalid_coverage_interval"));
    group.end_mm = group.start_mm = 30;
    CHECK(has(outer(cable), "invalid_coverage_interval"));
    group.conductors.clear();
    CHECK(has(outer(cable), "missing_group_identity_or_members"));
    group.end_a = end_spec(Bond::PigtailToPin, "J1.3");
    group.end_a.pigtail_mm = std::numeric_limits<double>::max();
    cable.f_max_hz = 1e12;
    CHECK(has(outer(cable), "impedance_out_of_range", "A"));
    cable.f_max_hz = std::numeric_limits<double>::quiet_NaN();
    group.braid_coverage_pct = std::numeric_limits<double>::infinity();
    const auto invalid = Engine::audit(cable);
    CHECK(has(invalid, "invalid_propagation_data"));
    CHECK_FALSE(invalid.lambda_over_20_mm);
    CHECK(parsed(invalid.json).obj_val.at("f_max_hz").kind == detail::JsonValue::Kind::Null);
    cable.cable = "bad\nname";
    CHECK_THROWS_AS(Engine::audit(cable), std::invalid_argument);
}

TEST_CASE("Reordering the physical inventory preserves every schedule row", "[item692]") {
    auto cable = fixture();
    cable.construction = ShieldConstruction::S_FTP;
    auto& pair = cable.groups["inner"];
    pair = cable.groups.at("outer");
    pair.layer = ShieldLayer::TwistedPair;
    pair.material = ShieldMaterial::Foil;
    pair.braid_coverage_pct.reset();
    pair.end_b = end_spec(Bond::HybridRC, "J2.shell");
    const auto report = Engine::audit(cable);
    REQUIRE(report.status == Status::Pass);
    const auto schedule = detail::read_csv(report.csv, "shield");
    REQUIRE(schedule.size() == 3);
    REQUIRE(schedule[1].size() == 25);
    REQUIRE(schedule[2].size() == 25);
    CHECK(schedule[1][1] == "inner");
    CHECK(schedule[2][1] == "outer");
    CHECK(schedule[2][10] == "360_deg_backshell_clamp at J1.shell");
    CHECK(schedule[2][15] == "direct_chassis_ground at J2.shell");
    CHECK(schedule[2][23].empty());
    cable.groups = {{"inner", pair}, {"outer", cable.groups.at("outer")}};
    cable.conductors = {{"P-", "pair-1"}, {"P+", "pair-1"}};
    const auto reordered = Engine::audit(cable);
    CHECK(reordered.csv == report.csv);
    CHECK(reordered.json == report.json);
    CHECK(parsed(report.json).obj_val.at("groups").obj_val.size() == 2);
}

TEST_CASE("The shop schedule and JSON preserve endpoint, drain and inspection evidence", "[item692]") {
    auto cable = fixture();
    cable.cable = "W,\"1\"";
    auto& group = cable.groups.at("outer");
    group.end_a = end_spec(Bond::PigtailToPin, "J1.7");
    group.end_b = end_spec(Bond::HybridRC, "J2.shell");
    group.drain = ShieldDrain{"D1", 24, 1020, true};
    group.junctions["J3"] = {"4", "4", ShieldNet::Shield, ShieldNet::Shield, true};
    cable.emi.max_pigtail_mm = 5;
    const auto report = Engine::audit(cable);
    const auto document = parsed(report.json);
    CHECK(document.obj_val.at("status").str_val == "FAIL");
    CHECK(document.obj_val.at("cable").str_val == cable.cable);
    CHECK(document.obj_val.at("emi_class").str_val == "industrial");
    const auto& row = document.obj_val.at("groups").obj_val.at("outer").obj_val;
    CHECK(row.at("drain").obj_val.at("installed").bool_val);
    CHECK(row.at("end_a").obj_val.at("added_impedance_ohm").num_val == Catch::Approx(5.65486677646));
    CHECK(row.at("end_b").obj_val.at("capacitance_nf").num_val == 4.7);
    CHECK(row.at("junctions").obj_val.at("J3").obj_val.at("continuous").bool_val);
    CHECK(row.at("findings").arr_val.front().obj_val.at("code").str_val == "excessive_pigtail");
    const auto csv = detail::read_csv(report.csv, "shield");
    REQUIRE(csv.size() == 2);
    REQUIRE(csv[1].size() == csv[0].size());
    REQUIRE(csv[1].size() == 25);
    CHECK(csv[1][0] == cable.cable);
    CHECK(csv[1][7] == "D1");
    CHECK(csv[1][8] == "24");
    CHECK(csv[1][9] == "1020");
    CHECK(csv[1][10] == "pigtail_to_pin at J1.7 (10 mm)");
    CHECK(csv[1][13] == "9");
    CHECK(csv[1][15] == "hybrid_rc_ac_coupled at J2.shell (1 Mohm || 4.7 nF, 1000 V)");
    CHECK(csv[1][23] == "A excessive_pigtail, hf_chassis_bonds_required");
    CHECK(csv[1][24].find("Check continuity at J3 pin 4") != std::string::npos);
    CHECK(csv[1][24] == row.at("inspection").str_val);
}

}  // namespace
