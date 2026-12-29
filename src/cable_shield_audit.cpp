// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cable_shield_audit.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using Bond = ShieldBond;
using Status = ShieldStatus;
using Construction = ShieldConstruction;

void record(ShieldAssessment& result, Status status, const std::string& code,
            const std::string& location = {}) {
    result.status = std::max(result.status, status);
    result.findings.push_back({status, location, code});
}

bool positive(double value) {
    return std::isfinite(value) && value > 0;
}

bool chassis(Bond bond) {
    return bond == Bond::Clamp360 || bond == Bond::DirectChassis;
}

bool dc_bond(Bond bond) {
    return chassis(bond) || bond == Bond::SignalGround || bond == Bond::PigtailToPin;
}

bool high_frequency(const CableShieldModel& cable) {
    return (positive(cable.f_max_hz) && cable.f_max_hz >= 1e6) ||
           cable.use == ShieldUse::HighSpeed || cable.use == ShieldUse::MotorDrive;
}

void check_end(const CableShieldModel& cable, const ShieldEnd& end, const std::string& side,
               ShieldGroupResult& result, ShieldScreen& screen) {
    const auto missing = [&](const char* code) { record(result, Status::Unassessed, code, side); };
    const auto fail = [&](const char* code) { record(result, Status::Fail, code, side); };
    if (end.required == Bond::Unspecified || end.observed == Bond::Unspecified)
        missing("unspecified_termination");
    else if (end.required != end.observed)
        fail("wrong_bond");

    if (end.required != Bond::Unspecified && end.required != Bond::Floating && end.permitted_endpoint.empty())
        missing("unspecified_destination");
    if (end.required == Bond::Floating && !end.permitted_endpoint.empty())
        fail("floating_policy_has_destination");
    if (end.observed == Bond::Floating) {
        if (!end.endpoint.empty()) fail("unexpected_connection");
    } else if (end.observed != Bond::Unspecified) {
        if (end.endpoint.empty()) missing("unspecified_endpoint");
        else if (!end.permitted_endpoint.empty() && end.endpoint != end.permitted_endpoint)
            fail("wrong_endpoint");
    }

    if (end.observed == Bond::HybridRC) {
        if (!end.rc || !positive(end.rc->resistance_ohm) || !positive(end.rc->capacitance_nf) ||
            !positive(end.rc->voltage_rating_v)) {
            missing("incomplete_rc");
        } else if (high_frequency(cable) && positive(cable.f_max_hz)) {
            // At f_max the capacitor must carry more current than the parallel bleed resistor.
            const double xc = (1e9 / (2 * std::numbers::pi)) / cable.f_max_hz / end.rc->capacitance_nf;
            if (xc >= end.rc->resistance_ohm) fail("hybrid_not_capacitive_at_f_max");
        }
    }
    if (end.observed != Bond::PigtailToPin) return;
    if (!end.pigtail_mm || !positive(*end.pigtail_mm)) {
        missing("unspecified_pigtail_length");
        return;
    }

    // Lumped inductive reactance, not a measured transfer impedance per metre.
    screen.pigtail_nh = 0.9 * *end.pigtail_mm;
    if (positive(cable.f_max_hz)) {
        const double x = (2e-9 * std::numbers::pi * cable.f_max_hz) * *screen.pigtail_nh;
        if (positive(x)) screen.added_impedance_ohm = x;
        else missing("impedance_out_of_range");
    }
    const auto limit = cable.emi.max_pigtail_mm;
    if (!limit || !std::isfinite(*limit) || *limit < 0) {
        if (high_frequency(cable) || limit) missing("unspecified_pigtail_limit");
    } else if (*end.pigtail_mm > *limit) {
        fail("excessive_pigtail");
    }
}

int check_junctions(const CableShieldGroup& group, ShieldGroupResult& result) {
    int bonds = 0;
    for (const auto& [id, joint] : group.junctions) {
        if (id.empty() || joint.required_pin.empty() || joint.permitted_net == ShieldNet::Unspecified ||
            joint.permitted_net == ShieldNet::Active)
            record(result, Status::Unassessed, "unspecified_junction_policy", id);
        if (joint.observed_pin.empty())
            record(result, Status::Fail, "unassigned_shield_pin", id);
        else if (!joint.required_pin.empty() && joint.observed_pin != joint.required_pin)
            record(result, Status::Fail, "wrong_shield_pin", id);
        if (!joint.continuous)
            record(result, Status::Unassessed, "continuity_unknown", id);
        else if (!*joint.continuous)
            record(result, Status::Fail, "broken_shield", id);

        if (joint.observed_net == ShieldNet::Unspecified)
            record(result, Status::Unassessed, "junction_net_unknown", id);
        else if (joint.observed_net == ShieldNet::Active)
            record(result, Status::Fail, "active_signal_on_shield", id);
        else if (joint.permitted_net != ShieldNet::Unspecified && joint.permitted_net != joint.observed_net)
            record(result, Status::Fail, "unexpected_junction_bond", id);
        if (joint.observed_net == ShieldNet::Chassis || joint.observed_net == ShieldNet::SignalGround)
            ++bonds;
    }
    return bonds;
}

void check_bonds(const CableShieldModel& cable, const CableShieldGroup& group,
                 std::optional<double> lambda_limit, ShieldGroupResult& result) {
    check_end(cable, group.end_a, "A", result, result.end_a);
    check_end(cable, group.end_b, "B", result, result.end_b);
    const int intermediate = check_junctions(group, result);
    const Bond a = group.end_a.observed, b = group.end_b.observed;
    // Defer the two-end policy until both terminations can be assessed.
    const auto incomplete = [](const ShieldEnd& end, const ShieldScreen& screen) {
        return end.required == Bond::Unspecified || end.observed == Bond::Unspecified ||
               (end.observed == Bond::PigtailToPin && !screen.pigtail_nh);
    };
    if (incomplete(group.end_a, result.end_a) || incomplete(group.end_b, result.end_b)) return;

    const int open = (a == Bond::Floating) + (b == Bond::Floating);
    if (open == 2 && !intermediate) record(result, Status::Fail, "floating_shield");
    if (open == 1 && lambda_limit && cable.length_mm > *lambda_limit)
        record(result, Status::Fail, "single_ended_over_lambda_20");

    if (high_frequency(cable)) {
        const bool bonded = (chassis(a) && (chassis(b) || b == Bond::HybridRC)) ||
                            (chassis(b) && a == Bond::HybridRC);
        if (!bonded) record(result, Status::Fail, "hf_chassis_bonds_required");
    } else if (cable.use == ShieldUse::PrecisionAnalog) {
        const int count = intermediate + dc_bond(a) + dc_bond(b);
        if (count > 1) record(result, Status::Fail, "dc_ground_loop");
        if (count == 0) record(result, Status::Fail, "no_dc_reference");
    }
}

void check_material(const CableShieldModel& cable, const CableShieldGroup& group, ShieldGroupResult& result) {
    if (!std::isfinite(group.start_mm) || group.start_mm < 0 || !positive(group.end_mm) ||
        group.end_mm <= group.start_mm || group.end_mm > cable.length_mm)
        record(result, Status::Unassessed, "invalid_coverage_interval");
    if (group.material == ShieldMaterial::Unspecified)
        record(result, Status::Unassessed, "unspecified_material");
    if (group.material == ShieldMaterial::Braid) {
        const auto pct = group.braid_coverage_pct;
        if (!pct || !std::isfinite(*pct) || *pct < 0 || *pct > 100 ||
            !positive(cable.emi.min_braid_coverage_pct) || cable.emi.min_braid_coverage_pct > 100)
            record(result, Status::Unassessed, "invalid_braid_data");
        else if (*pct < cable.emi.min_braid_coverage_pct)
            record(result, Status::Fail, "insufficient_braid_coverage");
    }
}

void check_drain(const CableShieldModel& cable, const CableShieldGroup& group, ShieldGroupResult& result) {
    const auto needs_drain = [](const ShieldEnd& end) {
        return end.required == Bond::PigtailToPin || end.observed == Bond::PigtailToPin;
    };
    if (group.drain) {
        const auto& d = *group.drain;
        if (d.wire.empty() || d.awg < 1 || d.awg > 40 || !positive(d.length_mm) || !d.installed)
            record(result, Status::Unassessed, "incomplete_drain");
        const auto tail = [](const ShieldEnd& end) {
            return end.observed == Bond::PigtailToPin ? end.pigtail_mm.value_or(0) : 0;
        };
        if (positive(d.length_mm) && tail(group.end_a) + tail(group.end_b) > d.length_mm)
            record(result, Status::Fail, "drain_shorter_than_pigtails");
        if (d.installed == false) record(result, Status::Fail, "missing_drain");
        if (cable.conductors.contains(d.wire)) record(result, Status::Fail, "drain_is_signal_wire");
    } else if (needs_drain(group.end_a) || needs_drain(group.end_b)) {
        record(result, Status::Fail, "missing_drain");
    }
}

using Members = std::set<std::string>;

void check_topology(const CableShieldModel& cable, CableShieldReport& report) {
    Members wires;
    std::map<std::string, Members> pairs;
    for (const auto& [wire, pair] : cable.conductors) {
        wires.insert(wire);
        if (!pair.empty()) pairs[pair].insert(wire);
    }
    if (wires.empty() || wires.contains("") || cable.groups.empty())
        record(report, Status::Unassessed, "incomplete_topology");
    for (const auto& [pair, members] : pairs)
        if (members.size() != 2) record(report, Status::Fail, "invalid_twisted_pair", pair);

    const auto type = cable.construction;
    const bool coax = type == Construction::DoubleBraidCoax;
    int outer = 0, inner = 0;
    Members shielded_pairs;
    for (const auto& [id, group] : cable.groups) {
        auto& result = report.groups[id];
        if (id.empty() || group.conductors.empty())
            record(result, Status::Unassessed, "missing_group_identity_or_members");
        const auto& members = group.conductors;
        ShieldMaterial expected = ShieldMaterial::Braid;
        if (group.layer == ShieldLayer::TwistedPair) {
            const auto first = members.empty() ? cable.conductors.end() : cable.conductors.find(*members.begin());
            if (first == cable.conductors.end() || first->second.empty() || members != pairs.at(first->second))
                record(result, Status::Fail, "wrong_pair_members");
            else if (!shielded_pairs.insert(first->second).second && type == Construction::S_FTP)
                record(result, Status::Fail, "duplicate_pair_shield");
            expected = ShieldMaterial::Foil;
        } else {
            if (members != wires) record(result, Status::Fail, "wrong_shield_members");
            if (group.layer == ShieldLayer::Overall) {
                ++outer;
                if (type == Construction::F_UTP) expected = ShieldMaterial::Foil;
            } else {
                ++inner;
            }
        }
        if (type != Construction::Custom && group.material != ShieldMaterial::Unspecified &&
            group.material != expected)
            record(result, Status::Fail, "wrong_shield_material");
    }
    if (type == Construction::Custom) return;
    const bool correct_wires = coax ? (wires.size() == 1 && pairs.empty()) : pairs.size() * 2 == wires.size();
    const auto expected_pairs = type == Construction::S_FTP ? pairs.size() : 0;
    if (!correct_wires || outer != 1 || inner != (coax ? 1 : 0) || shielded_pairs.size() != expected_pairs)
        record(report, Status::Fail, "construction_mismatch");
}

const char* name(Bond value) {
    constexpr std::array names{"unspecified", "360_deg_backshell_clamp", "direct_chassis_ground",
                               "hybrid_rc_ac_coupled", "pigtail_to_pin", "floating_unterminated",
                               "signal_gnd_return"};
    return names.at(static_cast<unsigned>(value));
}

const char* name(ShieldNet value) {
    constexpr std::array names{"unspecified", "shield", "chassis", "signal_gnd", "active_signal"};
    return names.at(static_cast<unsigned>(value));
}

const char* name(Status value) {
    constexpr std::array names{"PASS", "UNASSESSED", "FAIL"};
    return names.at(static_cast<unsigned>(value));
}

std::string number(std::optional<double> value, const char* absent = "null") {
    if (!value || !std::isfinite(*value)) return absent;
    char buf[64];
    const auto converted = std::to_chars(buf, buf + sizeof(buf), *value);
    return {buf, converted.ptr};
}

const char* boolean(std::optional<bool> value) {
    if (!value) return "null";
    return *value ? "true" : "false";
}

auto quoted_id(const std::string& text) {
    if (std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::invalid_argument("Control character in shield identifier");
    return std::quoted(text);
}

void write_findings(std::ostream& json, std::ostream& list, const ShieldAssessment& result) {
    json << R"("status":")" << name(result.status) << R"(","findings":[)";
    for (const auto& f : result.findings) {
        if (&f != &result.findings.front()) json << ',';
        json << R"({"status":")" << name(f.status) << R"(","location":)" << quoted_id(f.location)
             << R"(,"code":)" << std::quoted(f.code) << '}';
        if (list.tellp() > 0) list << ", ";
        if (!f.location.empty()) list << f.location << ' ';
        list << f.code;
    }
    json << ']';
}

void write_end(std::ostream& json, std::ostream& csv, const ShieldEnd& end, const ShieldScreen& screen) {
    json << R"({"required":")" << name(end.required) << R"(","permitted_endpoint":)" << quoted_id(end.permitted_endpoint)
         << R"(,"observed":")" << name(end.observed) << R"(","endpoint":)" << quoted_id(end.endpoint)
         << R"(,"pigtail_mm":)" << number(end.pigtail_mm) << R"(,"pigtail_nh":)" << number(screen.pigtail_nh)
         << R"(,"added_impedance_ohm":)" << number(screen.added_impedance_ohm);
    std::ostringstream spec;
    spec << name(end.required);
    if (!end.permitted_endpoint.empty()) spec << " at " << end.permitted_endpoint;
    if (end.pigtail_mm) spec << " (" << number(end.pigtail_mm) << " mm)";
    if (end.rc) {
        const auto& rc = *end.rc;
        json << R"(,"resistance_ohm":)" << number(rc.resistance_ohm)
             << R"(,"capacitance_nf":)" << number(rc.capacitance_nf)
             << R"(,"voltage_rating_v":)" << number(rc.voltage_rating_v);
        spec << " (" << number(rc.resistance_ohm / 1e6) << " Mohm || " << number(rc.capacitance_nf)
             << " nF, " << number(rc.voltage_rating_v) << " V)";
    }
    json << '}';
    csv << ',' << std::quoted(spec.str(), '"', '"') << ',' << name(end.observed) << ','
        << std::quoted(end.endpoint, '"', '"') << ',' << number(screen.pigtail_nh, "") << ','
        << number(screen.added_impedance_ohm, "");
}

void write_junctions(std::ostream& json, std::ostream& steps, const CableShieldGroup& group) {
    json << R"(,"junctions":{)";
    for (const auto& [id, joint] : group.junctions) {
        if (id != group.junctions.begin()->first) json << ',';
        json << quoted_id(id) << R"(:{"required_pin":)" << quoted_id(joint.required_pin)
             << R"(,"observed_pin":)" << quoted_id(joint.observed_pin)
             << R"(,"permitted_net":")" << name(joint.permitted_net)
             << R"(","observed_net":")" << name(joint.observed_net)
             << R"(","continuous":)" << boolean(joint.continuous) << '}';
        steps << " Check continuity at " << id << " pin " << joint.required_pin
              << " to " << name(joint.permitted_net) << '.';
    }
    json << '}';
}

void write_report(const CableShieldModel& cable, CableShieldReport& report) {
    constexpr std::array constructions{"custom", "S/FTP", "F/UTP", "S/UTP", "double_braid_coax"};
    constexpr std::array uses{"unspecified", "general", "precision_analog", "high_speed", "motor_drive"};
    constexpr std::array layers{"overall", "twisted_pair", "coax_inner"};
    constexpr std::array materials{"unspecified", "foil", "braid", "spiral"};
    std::ostringstream json, csv, common;
    json.imbue(std::locale::classic());
    csv.imbue(std::locale::classic());
    json << R"({"schema_version":1,"cable":)" << quoted_id(cable.cable)
         << R"(,"construction":")" << constructions.at(static_cast<unsigned>(cable.construction))
         << R"(","use":")" << uses.at(static_cast<unsigned>(cable.use))
         << R"(","length_mm":)" << number(cable.length_mm) << R"(,"f_max_hz":)" << number(cable.f_max_hz)
         << R"(,"velocity_factor":)" << number(cable.velocity_factor)
         << R"(,"lambda_over_20_mm":)" << number(report.lambda_over_20_mm)
         << R"(,"emi_class":)" << quoted_id(cable.emi.id)
         << R"(,"min_braid_coverage_pct":)" << number(cable.emi.min_braid_coverage_pct)
         << R"(,"max_pigtail_mm":)" << number(cable.emi.max_pigtail_mm) << ',';
    write_findings(json, common, report);
    json << R"(,"conductors":{)";
    for (const auto& [id, pair] : cable.conductors) {
        if (id != cable.conductors.begin()->first) json << ',';
        json << quoted_id(id) << ':' << quoted_id(pair);
    }
    json << R"(},"groups":{)";
    csv << "cable,group,layer,material,start_mm,end_mm,braid_pct,drain,awg,drain_mm,"
           "end_a,observed_a,endpoint_a,a_nh,a_added_ohm,end_b,observed_b,endpoint_b,b_nh,b_added_ohm,"
           "f_max_hz,group_status,cable_status,violations,inspection\n";
    for (const auto& [id, group] : cable.groups) {
        const auto& result = report.groups.at(id);
        const auto layer = layers.at(static_cast<unsigned>(group.layer));
        const auto material = materials.at(static_cast<unsigned>(group.material));
        if (id != cable.groups.begin()->first) json << ',';
        json << quoted_id(id) << R"(:{"layer":")" << layer << R"(","material":")" << material
             << R"(","start_mm":)" << number(group.start_mm) << R"(,"end_mm":)" << number(group.end_mm)
             << R"(,"braid_pct":)" << number(group.braid_coverage_pct) << R"(,"conductors":[)";
        std::ostringstream steps, findings;
        steps << "Verify coverage over";
        for (const auto& wire : group.conductors) {
            if (wire != *group.conductors.begin()) json << ',';
            json << quoted_id(wire);
            steps << ' ' << wire;
        }
        steps << ". Inspect both bonds and isolation.";
        json << ']';
        csv << std::quoted(cable.cable, '"', '"') << ',' << std::quoted(id, '"', '"') << ',' << layer
            << ',' << material << ',' << number(group.start_mm) << ',' << number(group.end_mm)
            << ',' << number(group.braid_coverage_pct, "");
        if (group.drain) {
            const auto& d = *group.drain;
            json << R"(,"drain":{"wire":)" << quoted_id(d.wire) << R"(,"awg":)" << d.awg
                 << R"(,"length_mm":)" << number(d.length_mm) << R"(,"installed":)" << boolean(d.installed) << '}';
            csv << ',' << std::quoted(d.wire, '"', '"') << ',' << d.awg << ',' << number(d.length_mm);
            steps << " Verify drain " << d.wire << " and its endpoint.";
        } else {
            csv << ",,,";
        }
        json << R"(,"end_a":)";
        write_end(json, csv, group.end_a, result.end_a);
        json << R"(,"end_b":)";
        write_end(json, csv, group.end_b, result.end_b);
        write_junctions(json, steps, group);
        json << R"(,"inspection":)" << std::quoted(steps.str()) << ',';
        findings << common.str();
        write_findings(json, findings, result);
        json << '}';
        csv << ',' << number(cable.f_max_hz) << ',' << name(result.status) << ',' << name(report.status)
            << ',' << std::quoted(findings.str(), '"', '"') << ',' << std::quoted(steps.str(), '"', '"') << '\n';
    }
    json << "}}\n";
    report.json = json.str();
    report.csv = csv.str();
}

}  // namespace

CableShieldReport CableShieldAuditEngine::audit(const CableShieldModel& cable) {
    CableShieldReport report;
    if (cable.cable.empty() || cable.use == ShieldUse::Unspecified || !positive(cable.length_mm))
        record(report, Status::Unassessed, "incomplete_cable");
    constexpr double speed_mm_s = 299'792'458'000.0;
    if (positive(cable.f_max_hz) && positive(cable.velocity_factor) && cable.velocity_factor <= 1) {
        const double limit = (speed_mm_s / 20) * cable.velocity_factor / cable.f_max_hz;
        if (positive(limit)) report.lambda_over_20_mm = limit;
    }
    if (!report.lambda_over_20_mm) record(report, Status::Unassessed, "invalid_propagation_data");
    check_topology(cable, report);
    for (const auto& [id, group] : cable.groups) {
        auto& result = report.groups.at(id);
        check_material(cable, group, result);
        check_drain(cable, group, result);
        check_bonds(cable, group, report.lambda_over_20_mm, result);
        report.status = std::max(report.status, result.status);
    }
    write_report(cable, report);
    return report;
}

}  // namespace kr
