// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/compliance_audit.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {

using namespace kr;
using Status = ComplianceStatus;
const VariantCostPart capacitor{"Materials Co", "CAP-A", "Lib:C"};
const std::string today = "2026-06-30";

std::string change(std::string s, const std::string& before, const std::string& after) {
    return s.replace(s.find(before), before.size(), after);
}

const std::string lead = R"(<Substance scope="body" cas="7439-92-1" ppm="1000"/>)";
const std::string rohs = R"(<?xml version="1.0"?>
<Declaration kind="rohs" standard="IPC-1752A" manufacturer="Materials Co"
 mpn='CAP-A' package="Lib:C" revision="B" jurisdiction="EU" issuer="Quality &amp; Lab"
 issued="2026-01-01" retrieved="2026-01-02" expires="2027-01-01" signed="true" complete="true">
 <Substance scope="body" cas="7439-92-1" ppm="1000"/>
 <Substance scope="body" cas="7440-43-9" ppm="100"/>
 <Substance scope="body" cas="7439-97-6" ppm="1000"/>
 <Substance scope="body" cas="18540-29-9" ppm="1000"/>
 <Substance scope="body" cas="59536-65-1" ppm="1000"/>
 <Substance scope="body" cas="32534-81-9" ppm="1000"/>
 <Substance scope="body" cas="117-81-7" ppm="1000"/>
 <Substance scope="body" cas="85-68-7" ppm="1000"/>
 <Substance scope="body" cas="84-74-2" ppm="1000"/>
 <Substance scope="body" cas="84-69-5" ppm="1000"/>
</Declaration>)";

const std::string common = R"({"manufacturer":"Materials Co","mpn":"CAP-A","package":"Lib:C",
 "revision":"B","jurisdiction":"EU","issuer":"Factory","issued":"2026-01-01",
 "retrieved":"2026-02-01","expires":"2027-01-01","signed":true,)";
const std::string reach = common + R"("standard":"IPC-1754","kind":"reach","complete":true,
 "substances":[{"scope":"connector","cas":"7439-92-1","ppm":1000}]})";
const std::string minerals = common + R"("standard":"IPC-1755","kind":"3tg","tin":"conflict_free",
 "tantalum":"not_present","tungsten":"not_present","gold":"conflict_free"})";
const std::string lifecycle = common + R"("standard":"snapshot","kind":"lifecycle",
 "lifecycle":"Active","single_source":false})";

void add_set(ComplianceAuditor& audit, const std::string& mpn = "CAP-A",
             const std::string& supply = lifecycle) {
    for (const auto* doc : {&rohs, &reach, &minerals, &supply})
        audit.ingest(change(*doc, "CAP-A", mpn));
}

PartCompliance assess(const std::string& document, const std::string& day = today) {
    ComplianceAuditor audit(day, "EU");
    audit.ingest(document);
    return audit.assess(capacitor, "B");
}

std::string exempt(const std::string& code, const std::string& application, int ppm) {
    const auto attributes = "ppm=\"" + std::to_string(ppm) + "\" exemption=\"" + code +
        "\" application=\"" + application + R"(" valid_from="2026-01-01" valid_until="2026-06-30")";
    return change(rohs, R"(ppm="1000")", attributes);
}

AlternateParameters parameters() {
    return {capacitor, "0603", "100nF", "X7R", {{"1", "VCC"}, {"2", "GND"}},
            25.0, 0.1, 0.2, -40, 125, 10, 0.08};
}

}  // namespace

TEST_CASE("All ten homogeneous material limits are inclusive and apply independently", "[compliance]") {
    const auto result = assess(rohs);
    CHECK(result.status == Status::Unassessed);
    REQUIRE(result.rohs.status == Status::Pass);
    const auto& doc = result.rohs.documents.at(0);
    CHECK(doc.issuer == "Quality & Lab");
    CHECK(doc.sha256 == input_sha256(rohs));
    REQUIRE(doc.substances.size() == 10);
    for (const auto& s : doc.substances) {
        CAPTURE(s.cas);
        CHECK(s.ppm == s.limit_ppm);
        CHECK(s.limit_ppm == (s.cas == "7440-43-9" ? 100 : 1000));
        const auto key = "cas=\"" + s.cas + "\" ppm=\"";
        CHECK(assess(change(rohs, key, key + "1")).rohs.status == Status::NonCompliant);
    }
    CHECK(assess(change(rohs, lead, "")).rohs.status == Status::Unassessed);
    CHECK(assess(change(rohs, "complete=\"true\"", "")).rohs.status == Status::Unassessed);
    const auto plating = change(change(lead, "body", "plating"), "1000", "1000.001");
    CHECK(assess(change(rohs, lead, lead + plating)).rohs.status == Status::NonCompliant);
    CHECK(assess(change(rohs, lead, lead + change(lead, "body", "plating"))).rohs.status == Status::Unassessed);
}

TEST_CASE("Exemptions apply only to the dated lead application and concentration", "[compliance]") {
    for (const auto& xml : {exempt("6(c)", "copper_alloy", 40000),
                            exempt("7(a)", "high_melting_solder", 850000),
                            exempt("7(c)-I", "glass_or_ceramic", 2000)}) {
        CAPTURE(xml);
        CHECK(assess(xml).rohs.status == Status::Pass);
        const auto later = assess(xml, "2026-07-01");
        CHECK(later.rohs.status == Status::NonCompliant);
        const auto& checks = later.rohs.documents.at(0).substances;
        const auto row = std::find_if(checks.begin(), checks.end(), [](const auto& s) {
            return s.cas == "7439-92-1";
        });
        REQUIRE(row != checks.end());
        CHECK(row->reason == "expired exemption");
        CHECK(row->valid_until == today);
        CHECK(assess(change(xml, "valid_from=\"2026-01-01\"", "")).rohs.status == Status::NonCompliant);
    }
    const auto alloy = exempt("6(c)", "copper_alloy", 30000);
    for (const auto& xml : {exempt("6(c)", "copper_alloy", 40001),
                            exempt("7(a)", "high_melting_solder", 849999),
                            exempt("7(c)-I", "copper_alloy", 2000),
                            exempt("unknown", "copper_alloy", 30000),
                            change(alloy, "2026-06-30", "2026-02-29"),
                            change(alloy, "valid_from=\"2026-01-01", "valid_from=\"2026-07-01"),
                            change(change(alloy, "7440-43-9", "7439-92-1"), "7439-92-1", "7440-43-9")})
        CHECK(assess(xml).rohs.status == Status::NonCompliant);
}

TEST_CASE("REACH uses SVHC mass in each article independently of the RoHS material", "[compliance]") {
    CHECK(assess(reach).reach.status == Status::Pass);
    const auto above = assess(change(reach, "1000", "1000.01"));
    REQUIRE(above.reach.status == Status::NonCompliant);
    const auto& check = above.reach.documents.at(0).substances.at(0);
    CHECK(check.scope == "connector");
    CHECK(check.limit_ppm == 1000);
    CHECK(check.reason == "SVHC disclosure threshold exceeded");
    CHECK(above.rohs.status == Status::Unassessed);
    CHECK(assess(change(reach, "\"complete\":true", "\"complete\":false")).reach.status == Status::Unassessed);
    CHECK(assess(common + R"("kind":"reach","standard":"IPC-1752A","complete":true})").reach.status ==
          Status::Unassessed);
    CHECK(assess(common + R"("kind":"reach","standard":"IPC-1752A","complete":true,"substances":[]})")
          .reach.status == Status::Pass);
}

TEST_CASE("3TG provenance is independent, byte-addressed and required for every metal", "[compliance]") {
    const auto result = assess(minerals);
    REQUIRE(result.minerals.status == Status::Pass);
    const auto& doc = result.minerals.documents.at(0);
    CHECK(doc.sha256 == input_sha256(minerals));
    CHECK(doc.standard == "IPC-1755");
    CHECK(doc.issuer == "Factory");
    CHECK(doc.issued == "2026-01-01");
    CHECK(doc.retrieved == "2026-02-01");
    CHECK(doc.expires == "2027-01-01");
    CHECK(doc.signed_declaration);
    CHECK(doc.minerals.at("tin") == "conflict_free");
    CHECK(assess(rohs).minerals.documents.empty());
    CHECK(assess(change(minerals, "conflict_free", "adverse")).minerals.status == Status::NonCompliant);
    CHECK(assess(change(minerals, "not_present", "unknown")).minerals.status == Status::Unassessed);
    CHECK(assess(change(minerals, R"(,"gold":"conflict_free")", "")).minerals.status == Status::Unassessed);
}

TEST_CASE("Invalid, unsigned, future and expired evidence stays unassessed", "[compliance]") {
    for (const auto& doc : {change(minerals, "Factory", ""), change(minerals, "true", "false"),
                            change(minerals, "\"signed\":true,", ""),
                            change(minerals, "2026-02-01", "2026-07-01"),
                            change(minerals, "2026-01-01", "2026-02-02"),
                            change(minerals, "2027-01-01", "2026-06-29"),
                            change(minerals, "2027-01-01", "2026-13-01"),
                            change(minerals, "2027-01-01", "2026-0x-01")}) {
        CAPTURE(doc);
        const auto result = assess(doc);
        CHECK(result.minerals.status == Status::Unassessed);
        CHECK_FALSE(result.minerals.reason.empty());
    }
    CHECK(assess(minerals, "2027-01-01").minerals.status == Status::Pass);
    CHECK(assess(minerals, "2027-01-02").minerals.reason == "expired declaration");
    CHECK(assess(rohs, "2027-01-02").rohs.status == Status::Unassessed);
    CHECK(assess(change(reach, "\"signed\":true", "\"signed\":false")).reach.status == Status::Unassessed);
    auto stale = assess(lifecycle, "2027-01-02");
    CHECK(stale.lifecycle.status == Status::Unassessed);
    CHECK(stale.risk == SupplyRisk::Unknown);
}

TEST_CASE("A declaration matches the exact ordered package, manufacturer, jurisdiction and revision", "[compliance]") {
    ComplianceAuditor audit(today, "EU");
    add_set(audit);
    CHECK(audit.assess(capacitor, "B").status == Status::Pass);
    CHECK(audit.assess(capacitor, "C").status == Status::Unassessed);
    CHECK(audit.assess({"Other", "CAP-A", "Lib:C"}, "B").status == Status::Unassessed);
    CHECK(audit.assess({"Materials Co", "CAP-A", "Lib:CX"}, "B").status == Status::Unassessed);
    CHECK(audit.assess({"Materials Co", "cap-a", "Lib:C"}, "B").status == Status::Unassessed);
    ComplianceAuditor other(today, "GB");
    add_set(other);
    CHECK(other.assess(capacitor, "B").status == Status::Unassessed);
}

TEST_CASE("Fit overrides, excluded exports and lifecycle risk roll up per assembly", "[compliance]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260101) (generator "test")
      (title_block (rev "B"))
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (variants (variant (name "Lite")) (variant (name "Full")))
      (footprint "Lib:C" (layer "F.Cu") (at 1 2) (uuid "a") (path "/a")
        (property "Reference" "C1") (property "Value" "100nF")
        (property "Manufacturer" "Materials Co") (property "MPN" "CAP-A")
        (attr smd exclude_from_bom exclude_from_pos_files))
      (footprint "Lib:Q" (layer "F.Cu") (at 2 3) (uuid "b") (path "/b")
        (property "Reference" "U1") (property "Value" "CPU")
        (property "Manufacturer" "Materials Co") (property "MPN" "MCU")
        (variant (name "Lite") (dnp yes)) (variant (name "Full") (dnp no)))))");
    AssemblyVariantOptions options;
    options.project_json = "{}";
    options.variant = "Lite";
    const auto lite = audit_assembly_variant(pcb, options);
    options.variant = "Full";
    auto full = audit_assembly_variant(pcb, options);
    ComplianceAuditor auditor(today, "EU");
    add_set(auditor, "CAP-B");
    CHECK(auditor.audit(lite).status == Status::Unassessed);
    add_set(auditor);
    const auto good = auditor.audit(lite);
    REQUIRE(good.fitted.size() == 1);
    CHECK(good.variant == "Lite");
    CHECK(good.revision == "B");
    CHECK(good.fitted.front().reference == "C1");
    CHECK(good.fitted.front().assessment.as_of == today);
    CHECK(good.status == Status::Pass);
    CHECK(auditor.audit(full).status == Status::Unassessed);
    auto cpu = change(change(lifecycle, "Active", "NRND"), "false", "true");
    auditor.ingest(change(change(cpu, "CAP-A", "MCU"), "Lib:C", "Lib:Q"));
    const auto risk = auditor.audit(full);
    REQUIRE(risk.fitted.size() == 2);
    CHECK(risk.variant == "Full");
    CHECK(risk.status == Status::NonCompliant);
    CHECK(risk.fitted.back().reference == "U1");
    const auto& part = risk.fitted.back().assessment;
    CHECK(part.risk == SupplyRisk::NRND);
    CHECK(part.lifecycle.documents.at(0).single_source.value());
    CHECK(part.minerals.status == Status::Unassessed);
    CHECK(auditor.audit(lite) == good);
    std::reverse(full.parts.begin(), full.parts.end());
    CHECK(auditor.audit(full) == risk);
    for (auto& p : full.parts) p.dnp = true;
    CHECK(auditor.audit(full).fitted.empty());
    CHECK(auditor.audit(full).status == Status::Unassessed);
}

TEST_CASE("Ambiguous evidence and uncertain assembly identity cannot pass by ordering", "[compliance]") {
    ComplianceAuditor a(today, "EU"), b(today, "EU");
    add_set(a);
    add_set(a);
    REQUIRE(a.assess(capacitor, "B").status == Status::Pass);
    AssemblyVariantReport assembly;
    assembly.revision = "B";
    auto& part = assembly.parts.emplace_back();
    part.reference = "C1";
    part.manufacturer = capacitor.manufacturer;
    part.mpn = capacitor.order_code;
    part.package = capacitor.package;
    part.status = "unassessed";
    CHECK(a.audit(assembly).status == Status::Unassessed);
    const auto adverse = change(minerals, "conflict_free", "adverse");
    a.ingest(adverse);
    b.ingest(adverse);
    b.ingest(lifecycle);
    b.ingest(minerals);
    b.ingest(reach);
    b.ingest(rohs);
    const auto result = a.assess(capacitor, "B");
    CHECK(result == b.assess(capacitor, "B"));
    CHECK(result.minerals.documents.size() == 2);
    CHECK(result.minerals.status == Status::Unassessed);
    CHECK(result.minerals.reason == "ambiguous declarations");
}

TEST_CASE("Malformed normalized documents are rejected atomically", "[compliance]") {
    REQUIRE_THROWS_AS(ComplianceAuditor("2026-02-29", "EU"), std::invalid_argument);
    REQUIRE_THROWS_AS(ComplianceAuditor(today, ""), std::invalid_argument);
    ComplianceAuditor audit(today, "EU");
    for (const auto& bad : std::vector<std::string>{
             "", "[]", "{", "  <!DOCTYPE Declaration>", " <Declaration>",
             change(rohs, "Quality &amp;", "&custom;"), change(rohs, "Quality", "<"),
             change(rohs, "mpn='CAP-A'", "mpn='CAP-A' mpn='CAP-B'"),
             change(rohs, "mpn='CAP-A'", "mpn=CAP-A"), change(rohs, "mpn='CAP-A'", "mpn='CAP-A"),
             change(rohs, "</Declaration>", "</Other>"), rohs + "garbage", change(rohs, lead, lead + lead),
             change(rohs, "7439-92-1", "7439-92-0"), change(rohs, "7439-92-1", "50-00-0"),
             change(rohs, "7439-92-1", "123"), change(rohs, "ppm=\"1000\"", ""),
             change(rohs, "1000", "-1"), change(rohs, "1000", "1000001"),
             change(rohs, "1000", "1000.000000000000001"),
             change(reach, "1000", "1000.000000000000001"),
             change(rohs, "1000", "NaN"), change(rohs, "scope=", "unexpected='x' scope="),
             change(reach, "\"ppm\":1000", "\"ppm\":1000,\"ppm\":0"),
             change(reach, "1000", "\"1000\""), change(reach, "IPC-1754", "IPC-1755"),
             change(minerals, "IPC-1755", "IPC-1752A"), change(lifecycle, "snapshot", "bad"),
             change(minerals, "true", "1"), change(minerals, "\"Factory\"", "null"),
             change(minerals, "CAP-A", ""), change(minerals, "tin", "tin_extra")}) {
        CAPTURE(bad);
        CHECK_THROWS_AS(audit.ingest(bad), std::invalid_argument);
    }
    CHECK(audit.assess(capacitor, "B").rohs.documents.empty());
    add_set(audit);
    CHECK(audit.assess(capacitor, "B").status == Status::Pass);
}

TEST_CASE("Normalized self-closing XML sourcing declarations decode the five entities", "[compliance]") {
    const auto xml = R"( <Declaration kind='3tg' standard='IPC-1755' manufacturer='Materials Co'
      mpn='CAP-A' package='Lib:C' revision='B' jurisdiction='EU' issuer='&quot;&apos;&amp;&lt;&gt;'
      issued='2026-01-01' retrieved='2026-01-02' expires='2027-01-01' signed='true'
      tin='conflict_free' tungsten='conflict_free' tantalum='not_present' gold='not_present'/>)";
    auto result = assess(xml);
    REQUIRE(result.minerals.status == Status::Pass);
    CHECK(result.minerals.documents.at(0).issuer == "\"'&<>");
}

TEST_CASE("Alternate ratings must cover the full derated envelope", "[compliance]") {
    ComplianceAuditor auditor(today, "EU");
    add_set(auditor, "CAP-B");
    const auto required = parameters();
    auto candidate = required;
    candidate.part.order_code = "CAP-B";
    auto check = [&] { return AlternateEquivalenceChecker::check(required, candidate, auditor, "B"); };
    CHECK(check().equivalent);
    candidate.voltage_v = 50;
    candidate.temperature_min_c = -55;
    candidate.temperature_max_c = 150;
    candidate.tolerance_pct = 5;
    candidate.esr_ohm = 0.04;
    const auto good = check();
    CHECK(good.equivalent);
    CHECK(good == check());
    CHECK(good.candidate.part.order_code == "CAP-B");
    CHECK(good.candidate.risk == SupplyRisk::Low);
    candidate.voltage_v = 16;
    candidate.esr_ohm = 0.081;
    const auto bad = check();
    CHECK_FALSE(bad.equivalent);
    REQUIRE(bad.passed.size() == 18);
    for (const auto& [name, pass] : bad.passed) {
        CAPTURE(name);
        CHECK(pass == (name != "voltage_v" && name != "esr_ohm"));
    }
    candidate.current_a = 0.05;
    candidate.power_w = 0.19;
    candidate.temperature_min_c = -20;
    candidate.temperature_max_c = 85;
    candidate.tolerance_pct = 11;
    candidate.dielectric = "Y5V";
    candidate.pins["1"] = "GND";
    candidate.footprint = "0805";
    candidate.value = "10nF";
    candidate.part.package = "Lib:CX";
    const auto mismatch = check();
    CHECK_FALSE(mismatch.equivalent);
    for (const auto& [name, pass] : mismatch.passed) {
        CAPTURE(name);
        CHECK(pass == (name == "identity"));
    }
}

TEST_CASE("Alternate checks fail closed for missing, inverted and non-finite ratings", "[compliance]") {
    ComplianceAuditor audit(today, "EU");
    add_set(audit);
    auto required = parameters(), candidate = parameters();
    required.dielectric = "C0G";
    candidate.dielectric = "Y5V";
    candidate.pins.clear();
    candidate.esr_ohm.reset();
    candidate.voltage_v = std::numeric_limits<double>::infinity();
    candidate.power_w.reset();
    candidate.current_a = std::numeric_limits<double>::quiet_NaN();
    candidate.temperature_min_c = 140;
    candidate.tolerance_pct = -1;
    const auto result = AlternateEquivalenceChecker::check(required, candidate, audit, "B");
    CHECK_FALSE(result.equivalent);
    for (const auto* key : {"dielectric", "pinout", "esr_ohm", "voltage_v", "current_a", "power_w",
                            "temperature_min_c", "temperature_max_c", "tolerance_pct"})
        CHECK_FALSE(result.passed.at(key));
    CHECK_FALSE(AlternateEquivalenceChecker::check({}, {}, audit, "B").equivalent);
    required.esr_ohm.reset();
    required.dielectric.clear();
    candidate = required;
    candidate.omit_capacitor_checks = true;
    CHECK_FALSE(AlternateEquivalenceChecker::check(required, candidate, audit, "B").equivalent);
    required.omit_capacitor_checks = true;
    CHECK(AlternateEquivalenceChecker::check(required, candidate, audit, "B").equivalent);
}

TEST_CASE("Lifecycle and compliance failures veto an otherwise suitable alternate", "[compliance]") {
    const auto required = parameters();
    auto candidate = required;
    candidate.part.order_code = "CAP-B";
    for (const auto& [state, expected] : std::map<std::string, SupplyRisk>{
             {"NRND", SupplyRisk::NRND}, {"EOL", SupplyRisk::EOL}, {"LTB", SupplyRisk::LTB},
             {"unknown", SupplyRisk::Unknown}, {"Active", SupplyRisk::SingleSource}}) {
        CAPTURE(state);
        ComplianceAuditor audit(today, "EU");
        auto supply = change(lifecycle, "Active", state);
        if (state == "Active") supply = change(supply, "false", "true");
        add_set(audit, "CAP-B", supply);
        const auto report = AlternateEquivalenceChecker::check(required, candidate, audit, "B");
        CHECK_FALSE(report.equivalent);
        CHECK_FALSE(report.passed.at("lifecycle"));
        CHECK(report.candidate.risk == expected);
        CHECK(report.passed.at("3tg"));
        CHECK(report.passed.at("compliance"));
    }
    ComplianceAuditor audit(today, "EU");
    audit.ingest(change(change(rohs, "1000", "1001"), "CAP-A", "CAP-B"));
    audit.ingest(change(lifecycle, "CAP-A", "CAP-B"));
    const auto report = AlternateEquivalenceChecker::check(required, candidate, audit, "B");
    CHECK_FALSE(report.equivalent);
    CHECK_FALSE(report.passed.at("rohs"));
    CHECK_FALSE(report.passed.at("reach"));
    CHECK_FALSE(report.passed.at("3tg"));
    CHECK(report.passed.at("lifecycle"));
}
