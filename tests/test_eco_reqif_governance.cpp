// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/eco_reqif_governance.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
using std::string;
using Engine = ReqIfTraceabilityEngine;
using enum EcoRole;

constexpr EcoSeed lead{1}, qa{2};
const EcoTrust trust{{"lead", {eco_public_key(lead), {ElectricalLead, MechanicalLead}}},
                     {"alias", {eco_public_key(lead), {MechanicalLead}}},
                     {"qa", {eco_public_key(qa), {MechanicalLead, ManufacturingQA, ComplianceOfficer}}}};

TEST_CASE("Ed25519 matches RFC 8032 section 7.1 and rejects malformed encodings", "[eco687]") {
    const EcoSeed seed{0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a,
                       0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32,
                       0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
    const string key = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
    const string sig = "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                       "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b";
    REQUIRE(eco_public_key(seed) == key);
    CHECK(eco_sign(seed, "") == sig);
    CHECK(eco_verify(key, "", sig));
    CHECK_FALSE(eco_verify(key, "x", sig));
    CHECK_FALSE(eco_verify(key, "", sig.substr(2)));
    CHECK_FALSE(eco_verify(key, "", sig.substr(0, 64) + string(64, 'f')));
    CHECK_FALSE(eco_verify(string(64, 'f'), "", sig));
    CHECK_FALSE(eco_verify("01" + string(62, '0'), "", sig));
    CHECK_FALSE(eco_verify(string(64, '0'), "", sig));
    CHECK_FALSE(eco_verify("02" + string(62, '0'), "", sig));
    CHECK(eco_verify("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "\x72",
                     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
                     "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"));
    // 64 + 48 bytes requires a second SHA-512 padding block.
    EcoSeed boundary{};
    for (std::size_t j = 0; j < boundary.size(); ++j)
        boundary[j] = static_cast<std::uint8_t>(48 + 13 * j);
    CHECK(eco_sign(boundary, string(48, 'X')) ==
          "e607efbad5715e3bec7f669646acc35834b54d0520e309e639146f065244384f"
          "6f7aec53b0c50ce64b9979251dfe1074452ec0aca72e998ff575d05ad8843c0e");
}

TEST_CASE("ECO quorum binds role, identity, variant, file digests and generation", "[eco687]") {
    EcoProposal p{"ECO-7",
                  input_sha256("old"),
                  input_sha256("pcbA"),
                  "A",
                  {{"BOM", "R1", "4k", "5k"}, {"net", "V", "n1", "n2"}, {"rule", "clearance", "1", "2"}},
                  {ElectricalLead, MechanicalLead},
                  true,
                  {{"library", input_sha256("part")}}};
    EcoApprovalLedger ledger(p, trust);
    const auto sign = [&](EcoRole role, const string& who, const EcoSeed& seed) {
        return eco_sign(seed, ledger.payload(role, who));
    };
    CHECK_THROWS(ledger.payload(static_cast<EcoRole>(99), "lead"));
    const auto first = sign(ElectricalLead, "lead", lead);
    CHECK_FALSE(ledger.approve(ElectricalLead, "lead", sign(ElectricalLead, "lead", qa)));
    CHECK_FALSE(ledger.approve(ElectricalLead, "qa", first));
    CHECK_FALSE(ledger.approve(MechanicalLead, "lead", first));
    CHECK_FALSE(ledger.approve(ElectricalLead, "unknown", first));
    REQUIRE(ledger.approve(ElectricalLead, "lead", first));
    CHECK_FALSE(ledger.approve(ElectricalLead, "lead", first));
    CHECK_FALSE(ledger.approved());
    CHECK_FALSE(ledger.approve(MechanicalLead, "alias", sign(MechanicalLead, "alias", lead)));
    REQUIRE(ledger.approve(MechanicalLead, "qa", sign(MechanicalLead, "qa", qa)));
    REQUIRE(ledger.approved());
    const auto audit = ledger.audit_json();
    std::reverse(p.change_items.begin(), p.change_items.end());
    ledger.edit(p);
    CHECK(ledger.audit_json() == audit);
    auto edited = p;
    SECTION("one byte") {
        edited.candidate_snapshot_sha256 = input_sha256("pcbB");
    }
    SECTION("library") {
        edited.file_sha256["library"] = input_sha256("other");
    }
    SECTION("BOM") {
        edited.change_items[2].after = "6k";
    }
    SECTION("net") {
        edited.change_items[1].target = "V2";
    }
    SECTION("rule") {
        edited.change_items[0].after = "3";
    }
    SECTION("variant") {
        edited.variant_id = "B";
    }
    SECTION("policy") {
        edited.required_roles.insert(ManufacturingQA);
    }
    ledger.edit(edited);
    CHECK_FALSE(ledger.approved());
    const auto stale = ledger.audit_json();
    CHECK(stale.find("STALE_EDITED") != stale.rfind("STALE_EDITED"));
    ledger.edit(p);
    CHECK_FALSE(ledger.approve(ElectricalLead, "lead", first));
    CHECK_FALSE(ledger.approved());
    p.distinct_signers_required = false;
    ledger.edit(p);
    REQUIRE(ledger.approve(ElectricalLead, "lead", sign(ElectricalLead, "lead", lead)));
    REQUIRE(ledger.approve(MechanicalLead, "lead", sign(MechanicalLead, "lead", lead)));
    CHECK(ledger.approved());
    p.required_roles = {ComplianceOfficer};
    p.eco_id = "a\n\"\\";
    ledger.edit(p);
    CHECK(ledger.audit_json().find("a\\u000a\\\"\\\\") != string::npos);
    p.required_roles.clear();
    CHECK_THROWS_AS(ledger.edit(p), std::invalid_argument);
}

constexpr auto date = "2026-12-29T12:00:00Z";
const ReqIfRequirement power{
    "REQ-PWR-001",   "Power < 5 & > 2 \"V\"", "A", "5", "V", {"A", "B"}, {"Net:VCC", "RefDes:U1"},
    {"ERC", "SPICE"}};
const ReqIfRequirement thermal{
    "REQ-THERM-002", "Temperature", "2", "80", "degC", {"A"}, {"Layer:F.Cu", "Variant:A"}, {"Thermal"}};
const ReqIfRequirement emc{"REQ-EMC-004", "Emission", "3", "", "", {}, {"Rule:shield"}, {"EMC"}};

string replace_one(string xml, const string& from, const string& to) {
    const auto pos = xml.find(from);
    REQUIRE(pos != string::npos);
    return xml.replace(pos, from.size(), to);
}

TEST_CASE("ReqIF scalar exchange preserves identifiers, entities, structure and both link directions",
          "[eco687]") {
    const auto doc = Engine::create({thermal, power}, date);
    const auto xml = doc.xml();
    CHECK(xml == Engine::create({power, thermal}, date).xml());
    CHECK(Engine::parse(replace_one(xml, "<TITLE>Requirements", "<TITLE>Req<!-- break -->uirements") +
                        "<!-- end -->")
              .xml() == xml);
    CHECK(Engine::parse(replace_one(xml, "<VALUES>", "\r\n<VALUES>")).xml() == xml);
    CHECK(
        Engine::parse(replace_one(xml, "Power", "A\rB")).requirements().at(power.id).text.starts_with("A B"));
    CHECK_THROWS(Engine::create({power}, "2026-02-30T00:00:00Z"));
    CHECK_THROWS(Engine::create({power}, "2026-02-10T00:00:0xZ"));
    CHECK_THROWS(Engine::create({power}, "today"));
    CHECK(xml == Engine::parse("<?xml version='1.0'?>\n<!-- archived -->" + xml).xml());
    CHECK(doc.requirements().at(power.id).text == power.text);
    CHECK(doc.requirements().at(power.id).targets == power.targets);
    CHECK(doc.requirements().at(power.id).checks == power.checks);
    CHECK(doc.linked_requirements("Thermal") == std::set<string>{thermal.id});
    CHECK(doc.linked_requirements("Net:VCC") == std::set<string>{power.id});
    auto changed = replace_one(xml, "_spec\"", "_3a9d6fab-fce8-4f6a-b27a-d97421af813e\"");
    changed = replace_one(changed, "Power", "&#80;ower&#x3bc;&#x1f680;&apos;&#9;&#10;&#13;");
    changed = replace_one(changed, "<SOURCE>", "<REVERSE>");
    changed = replace_one(changed, "</SOURCE>", "</REVERSE>");
    changed = replace_one(changed, "<TARGET>", "<SOURCE>");
    changed = replace_one(changed, "</TARGET>", "</SOURCE>");
    changed = replace_one(changed, "<REVERSE>", "<TARGET>");
    changed = replace_one(changed, "</REVERSE>", "</TARGET>");
    const auto imported = Engine::parse(changed);
    CHECK(imported.xml().find("_3a9d6fab-fce8-4f6a-b27a-d97421af813e") != string::npos);
    CHECK(imported.requirements().at(power.id).targets == power.targets);
    CHECK(imported.requirements().at(power.id).text.starts_with("Power\xce\xbc\xf0\x9f\x9a\x80'\t\n\r"));
    CHECK(Engine::parse(imported.xml()).xml() == imported.xml());
}

TEST_CASE("ReqIF rejects DTDs, bad encodings, malformed links and resource excess", "[eco687]") {
    const auto xml = Engine::create({power}, date).xml();
    for (const string bad :
         {"&evil;", "&#0;", "&#xDFFF;", "&#1114112;", "&#x;", "<", "&", "\x01", "\xc0\x80", "\xe2\x80"})
        CHECK_THROWS_AS(Engine::parse(replace_one(xml, "Power", bad)), std::invalid_argument);
    CHECK_THROWS(Engine::parse("<!DOCTYPE REQ-IF [<!ENTITY evil SYSTEM 'file:///private'>]>" + xml));
    CHECK_THROWS(Engine::parse(replace_one(xml, "<SPEC-OBJECTS>", "<!DOCTYPE foo><SPEC-OBJECTS>")));
    CHECK_THROWS(Engine::parse(replace_one(xml, "_spec\"", "_header\"")));
    CHECK_THROWS(Engine::parse(replace_one(xml, "</VALUES>", "</VAL>")));
    CHECK_THROWS(Engine::parse(replace_one(xml, "<VALUES>", "<VALUES/><VALUES>")));
    CHECK_THROWS(Engine::parse(replace_one(xml, "_Text</", "unknown</")));
    CHECK_THROWS(Engine::parse(replace_one(xml, "A,B", "A,")));
    CHECK_THROWS(Engine::parse(
        replace_one(xml, "<OBJECT><SPEC-OBJECT-REF>REQ-PWR-001", "<OBJECT><SPEC-OBJECT-REF>missing")));
    CHECK_THROWS(Engine::parse(xml + "<x/>"));
    CHECK_THROWS(Engine::parse(replace_one(xml, "<VALUES>", "<VALUES xmlns='other'>")));
    CHECK_THROWS(
        Engine::parse(replace_one(xml, "<SPEC-ATTRIBUTES>",
                                  "<SPEC-ATTRIBUTES></SPEC-ATTRIBUTES></SPEC-OBJECT-TYPE><SPEC-OBJECT-TYPE "
                                  "IDENTIFIER='_other'><SPEC-ATTRIBUTES>")));
    CHECK_THROWS(Engine::parse(xml.substr(0, 100)));
    CHECK_THROWS(Engine::parse(string(4194305, ' ')));
    string deep;
    for (int i = 0; i < 50; ++i)
        deep += "<x>";
    CHECK_THROWS(Engine::parse(deep));
}

struct Release {
    Engine doc = Engine::create({power, thermal, emc}, date);
    std::map<string, ReqIfBuild> builds;
    std::vector<ReqIfEvidence> records;

    Release() {
        for (const string variant : {"A", "B"}) {
            auto& build = builds[variant];
            build.board_sha256 = input_sha256("board" + variant);
            build.schematic_sha256 = input_sha256("sheet");
            for (const auto& [id, req] : doc.requirements()) {
                if (!req.variants.empty() && !req.variants.contains(variant)) continue;
                build.targets.insert(req.targets.begin(), req.targets.end());
                for (const auto& check : req.checks) {
                    const auto report = variant + "-" + check + ".json";
                    build.report_sha256[report] = input_sha256(report);
                    records.push_back({id, variant, check, req.revision, req.sha256, build.board_sha256,
                                       build.schematic_sha256, report, build.report_sha256.at(report), 100});
                }
            }
        }
    }

    ReqIfCoverage matrix() const { return doc.coverage(builds, records, 110, trust); }
};

TEST_CASE("Coverage requires all current checks and reports per applicable variant", "[eco687]") {
    Release job;
    auto matrix = job.matrix();
    REQUIRE(matrix.rows.size() == 5);
    REQUIRE(matrix.complete());
    CHECK(matrix.json().find(job.records.front().report_sha256) != string::npos);
    CHECK(job.doc.coverage(job.builds, {}, 110).rows.front().status == "unverified");
    job.doc = Engine::create({emc, power, thermal}, "2026-12-30T00:00:00Z");
    CHECK(job.matrix().complete());
    CHECK(matrix.json().find("\"verified\":3") != string::npos);
    CHECK(matrix.json().find("\"verified\":2") != string::npos);
    std::reverse(job.records.begin(), job.records.end());
    CHECK(job.matrix().json() == matrix.json());
    REQUIRE(job.records.front().check == "SPICE");
    auto& e = job.records.front();
    auto& build = job.builds.at("B");
    string expected = "stale_after_edit";
    SECTION("board edit") {
        build.board_sha256 = input_sha256("boardC");
    }
    SECTION("sheet edit") {
        build.schematic_sha256 = input_sha256("sheet2");
    }
    SECTION("superseded evidence") {
        e.revision = "old";
    }
    SECTION("modified report") {
        build.report_sha256[e.report_id] = input_sha256("edited");
    }
    SECTION("changed text") {
        job.doc = Engine::parse(replace_one(job.doc.xml(), "Power", "Supply"));
    }
    SECTION("changed limit") {
        job.doc = Engine::parse(replace_one(job.doc.xml(), "THE-VALUE=\"5\"", "THE-VALUE=\"4\""));
    }
    SECTION("failed check") {
        e.verdict = ReqIfVerdict::Fail;
        expected = "failed";
    }
    SECTION("missing target") {
        build.targets.erase("RefDes:U1");
        expected = "unverified";
    }
    SECTION("deleted simulation") {
        build.report_sha256.erase(e.report_id);
        expected = "unverified";
    }
    SECTION("missing evidence") {
        job.records.erase(job.records.begin());
        expected = "unverified";
    }
    SECTION("duplicate evidence") {
        job.records.push_back(e);
        expected = "unverified";
    }
    SECTION("unknown verdict") {
        e.verdict = static_cast<ReqIfVerdict>(99);
        expected = "unverified";
    }
    SECTION("future timestamp") {
        e.timestamp = 111;
        expected = "unverified";
    }
    matrix = job.matrix();
    CHECK_FALSE(matrix.complete());
    REQUIRE(matrix.rows.back().requirement == power.id);
    CHECK(matrix.rows.back().status == expected);
    CHECK_FALSE(matrix.rows.back().issues.empty());
    CHECK(matrix.rows[0].status == "verified");
    CHECK(matrix.rows[2].status == "verified");
}

TEST_CASE("Splitting a requirement, ambiguous units and dangling objects block completion", "[eco687]") {
    Release job;
    auto selected = power;
    selected.variants = {"A"};
    job.doc = Engine::create({emc, thermal, selected}, date);
    CHECK(job.matrix().complete());
    CHECK(job.matrix().rows.size() == 4);
    auto split = power;
    split.id = "REQ-PWR-002";
    split.text.clear();
    split.targets.clear();
    split.checks.clear();
    split.variants = {"B"};
    job.doc = Engine::create({emc, thermal, power, split}, date);
    auto m = job.matrix();
    REQUIRE(m.rows.size() == 6);
    CHECK(m.orphan_requirements.contains(split.id));
    CHECK(m.json().find("missing_text_or_revision") != string::npos);
    CHECK_FALSE(m.complete());
    CHECK(m.rows[1].status == "verified");
    auto bad = power;
    bad.unit = "degrees";
    job.doc = Engine::create({bad}, date);
    for (auto& record : job.records)
        record.requirement_sha256 = job.doc.requirements().at(power.id).sha256;
    CHECK(job.matrix().rows[0].status == "unverified");
    CHECK(job.matrix().json().find("invalid_limit_or_unit") != string::npos);
    job.doc = Engine::parse(replace_one(job.doc.xml(), "_Design" + input_sha256("Net:VCC") + "</", "gone</"));
    CHECK(job.matrix().json().find("missing_object:gone") != string::npos);
    CHECK_FALSE(job.doc.coverage({}, job.records, 110).complete());
}

TEST_CASE("Waivers require signed rationale, expiry and a trusted compliance officer", "[eco687]") {
    Release job;
    auto& e = job.records.front();
    e.verdict = ReqIfVerdict::Waived;
    e.rationale = "temporary lab exception";
    e.expiry = 120;
    e.signer = "qa";
    e.signature = eco_sign(qa, e.waiver_payload());
    REQUIRE(job.matrix().complete());
    CHECK(job.matrix().rows.front().status == "waived_signed");
    CHECK(job.matrix().json().find(e.signature) != string::npos);
    CHECK_FALSE(job.doc.coverage(job.builds, job.records, 120, trust).complete());
    SECTION("edited rationale") {
        e.rationale += ".";
    }
    SECTION("unsigned") {
        e.signature.clear();
    }
    SECTION("empty rationale") {
        e.rationale = " ";
        e.signature = eco_sign(qa, e.waiver_payload());
    }
    SECTION("wrong role") {
        e.signer = "lead";
        e.signature = eco_sign(lead, e.waiver_payload());
    }
    SECTION("unlinked") {
        e.requirement = "missing";
        e.signature = eco_sign(qa, e.waiver_payload());
    }
    SECTION("no expiry") {
        e.expiry = 0;
        e.signature = eco_sign(qa, e.waiver_payload());
    }
    const auto matrix = job.matrix();
    REQUIRE_FALSE(matrix.complete());
    CHECK(matrix.orphan_waivers.contains(e.report_id));
    CHECK(matrix.rows.front().status == "unverified");
}
} // namespace
