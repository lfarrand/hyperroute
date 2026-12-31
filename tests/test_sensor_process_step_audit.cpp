// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/sensor_process_step_audit.hpp"

#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
using P = SensorProcess;
using D = SensorDecision;
using K = SensorSealKind;
using R = SensorSealRating;
using Step = SensorProcessStep;

// The package revisions, proof IDs and supplier clauses are local test data.
const SensorPackage sht{"SHTxx", "SHT41", "DFN4", "A"};
const SensorPackage mic{"T-series", "T5838", "LGA5", "B"};
const SensorPackage bme{"BME", "BME680", "LGA8", "C"};
const SensorPackage st{"ST MEMS", "LIS2DH12", "LGA12", "D"};

Step apply(const std::string& id, K kind, R rating, const std::string& proof = "seal-7") {
    return {id, SensorSealChange{"U1", kind, SensorSeal{rating, proof}}};
}

Step remove_seal(const std::string& id, K kind) {
    return {id, SensorSealChange{"U1", kind, std::nullopt}};
}

const Step wash{"wash", SensorExposure{{P::AqueousWash}}};
const Step tape = apply("tape", K::FactoryTape, R::WashProof);
const Step peel = remove_seal("peel", K::FactoryTape);
const Step cover = apply("cover", K::CoatingCover, R::CoatingOnly);
const Step coat{"coat", SensorExposure{{P::Acrylic}}};
const SensorClause protected_wash{"MIC-01", "Water at the acoustic port", D::Conditional, R::WashProof};

struct Trial {
    AssemblyVariantReport assembly;
    std::map<std::string, SensorQualification> qualification;
    SensorProcessRules rules;

    explicit Trial(const SensorPackage& package) {
        assembly.board_sha256 = "board-1";
        assembly.variant = "outdoor";
        assembly.revision = "7";
        add("U1", package);
    }

    void add(const std::string& ref, const SensorPackage& package) {
        AssemblyPart part;
        part.reference = ref;
        part.mpn = package.part_number;
        part.package = package.package;
        assembly.parts.push_back(part);
        qualification[ref] = {package.part_family, package.package_revision};
    }

    SensorProcessReport run(const std::vector<Step>& steps) const {
        return audit_sensor_process_steps(assembly, qualification, rules, steps);
    }
};

TEST_CASE("An SHTxx coating cover permits coating and cannot lift a wash ban", "[sensor1029]") {
    Trial trial(sht);
    trial.rules[sht][P::Acrylic] = {{"SHT-01", "6.1 Cover", D::Conditional, R::CoatingOnly}};
    trial.rules[sht][P::AqueousWash] = {{"SHT-01", "6.2 Wash", D::Forbidden}};
    const auto good = trial.run({cover, coat});
    REQUIRE(good.allowed_steps == std::vector<Step>{cover, coat});
    REQUIRE(good.checks.at(1).decision == D::Conditional);

    const auto bad = trial.run({cover, wash});
    REQUIRE(bad.allowed_steps == std::vector<Step>{cover});
    const auto& conflict = bad.checks.at(1);
    CHECK(conflict.reference == "U1");
    CHECK(conflict.step_id == "wash");
    CHECK(conflict.part == sht);
    CHECK(conflict.decision == D::Forbidden);
    CHECK(conflict.clauses.at(0).document_id == "SHT-01");
    CHECK(conflict.clauses.at(0).clause == "6.2 Wash");
    CHECK(trial.run({tape, wash}).checks.at(1).decision == D::Forbidden);
}

TEST_CASE("T5838 needs proved protection at the water step", "[sensor1029]") {
    Trial trial(mic);
    trial.rules[mic][P::AqueousWash] = {protected_wash};
    const std::vector<Step> protected_steps{tape, wash, peel};
    const auto good = trial.run(protected_steps);
    CHECK(good.board_sha256 == "board-1");
    CHECK(good.variant == "outdoor");
    CHECK(good.revision == "7");
    CHECK(good.allowed_steps == protected_steps);
    CHECK(good.first_conflict.empty());
    CHECK(good.checks.at(1).decision == D::Conditional);
    CHECK(good.checks.at(1).seals.at(K::FactoryTape).proof_id == "seal-7");
    CHECK(good.checks.at(2).seals.empty());

    const auto early = trial.run({tape, peel, wash});
    REQUIRE(early.allowed_steps == std::vector<Step>{tape, peel});
    REQUIRE(early.first_conflict.at("U1") == 2);
    const auto& exposed = early.checks.at(early.first_conflict.at("U1"));
    CHECK(exposed.step_id == "wash");
    CHECK(exposed.process == P::AqueousWash);
    CHECK(exposed.decision == D::Forbidden);
    CHECK(exposed.clauses == std::vector<SensorClause>{protected_wash});
    CHECK(trial.run({cover, wash}).checks.at(1).decision == D::Forbidden);
    const Step manual = apply("plug", K::ManualSeal, R::WashProof);
    const auto overlap = trial.run({manual, cover, remove_seal("lift", K::CoatingCover), wash});
    CHECK(overlap.checks.at(3).decision == D::Conditional);
    CHECK(trial.run({manual, remove_seal("open", K::ManualSeal), wash}).checks.at(2).decision == D::Forbidden);
}

TEST_CASE("An MSL request cannot cancel the BME680 presolder bake ban", "[sensor1029]") {
    Trial trial(bme);
    trial.rules[bme][P::PresolderBake] = {{"BME-02", "3.4 Presolder bake", D::Forbidden}};
    trial.rules[bme][P::BlowOff] = {{"BME-02", "3.5 Air", D::Allowed}};
    Step handling{"handling", SensorExposure{{P::BlowOff}}};
    CHECK(trial.run({handling}).allowed_steps == std::vector<Step>{handling});
    std::get<SensorExposure>(handling.action).msl_bake_requested = true;
    const auto bad = trial.run({handling});
    CHECK(bad.allowed_steps.empty());
    CHECK(bad.checks.at(0).decision == D::Allowed);
    CHECK(bad.checks.at(1).process == P::PresolderBake);
    CHECK(bad.checks.at(1).decision == D::Forbidden);
    CHECK(bad.checks.at(1).clauses.at(0).clause == "3.4 Presolder bake");
    for (bool request : {false, true}) {
        const auto direct = trial.run({{"bake", SensorExposure{{P::PresolderBake}, request}}});
        REQUIRE(direct.checks.size() == 1);
        CHECK(direct.checks.front().decision == D::Forbidden);
        CHECK(direct.allowed_steps.empty());
    }
}

TEST_CASE("ST MEMS ultrasonic cleaning needs engineering review", "[sensor1029]") {
    Trial trial(st);
    trial.rules[st][P::UltrasonicCleaning] = {{"ST-03", "7.1 Ultrasound", D::Advisory}};
    trial.rules[st][P::NoCleanRinse] = {{"ST-03", "7.2 Rinse", D::Allowed}};
    const Step rinse{"rinse", SensorExposure{{P::NoCleanRinse}}};
    const Step sonic{"sonic", SensorExposure{{P::UltrasonicCleaning}}};
    CHECK(trial.run({rinse}).allowed_steps == std::vector<Step>{rinse});
    const auto review = trial.run({sonic});
    CHECK(review.allowed_steps.empty());
    CHECK(review.checks.at(0).decision == D::Advisory);
    CHECK(review.checks.at(0).clauses.at(0).document_id == "ST-03");
}

TEST_CASE("Each chemical and cleaning process needs its own clause", "[sensor1029]") {
    Trial trial(sht);
    const std::vector<P> processes{P::AqueousWash, P::SolventWash, P::NoCleanRinse, P::BlowOff,
                                   P::UltrasonicCleaning, P::PresolderBake, P::Acrylic, P::Silicone,
                                   P::Urethane, P::Parylene, P::SolventCarrier};
    for (const auto process : processes) {
        trial.rules[sht][process] = {{"SHT-02", "8", D::Conditional, R::CoatingOnly}};
        const auto result = trial.run({cover, {"expose", SensorExposure{{process}}}});
        const bool is_coating = process == P::Acrylic || process == P::Silicone ||
            process == P::Urethane || process == P::Parylene || process == P::SolventCarrier;
        CHECK(result.checks.at(1).decision == (is_coating ? D::Conditional : D::Forbidden));
    }
    const Step mix{"mix", SensorExposure{{P::Silicone, P::SolventCarrier}}};
    CHECK(trial.run({cover, mix}).allowed_steps.size() == 2);
    trial.rules[sht][P::SolventCarrier] = {{"SHT-02", "9", D::Forbidden}};
    const auto bad = trial.run({cover, mix});
    CHECK(bad.allowed_steps == std::vector<Step>{cover});
    CHECK(bad.checks.at(1).decision == D::Conditional);
    CHECK(bad.checks.at(2).decision == D::Forbidden);
    trial.rules[sht].erase(P::SolventWash);
    CHECK(trial.run({{"clean", SensorExposure{{P::SolventWash}}}}).checks.at(0).decision == D::Incomplete);
}

TEST_CASE("The complete package key limits each supplier clause", "[sensor1029]") {
    Trial trial(mic);
    trial.rules[mic][P::AqueousWash] = {{"MIC-02", "2.1", D::Allowed}};
    REQUIRE(trial.run({wash}).allowed_steps.size() == 1);
    SECTION("Only the package revision changes") { trial.qualification["U1"].package_revision = "C"; }
    SECTION("Only the family changes") { trial.qualification["U1"].part_family = "Other"; }
    SECTION("Only the part number changes") { trial.assembly.parts.front().mpn = "T5838A"; }
    SECTION("Only the package changes") { trial.assembly.parts.front().package = "LGA6"; }
    SECTION("The supplier key also lacks a revision") {
        trial.qualification["U1"].package_revision.clear();
        auto blank = mic;
        blank.package_revision.clear();
        trial.rules[blank] = trial.rules.at(mic);
    }
    SECTION("The family is blank") { trial.qualification["U1"].part_family = " "; }
    SECTION("The part number is absent") { trial.assembly.parts.front().mpn.clear(); }
    SECTION("The package is absent") { trial.assembly.parts.front().package.clear(); }
    SECTION("The package has no process rules") { trial.rules[mic].clear(); }
    SECTION("The qualification is absent") { trial.qualification.clear(); }
    const auto result = trial.run({wash});
    CHECK(result.allowed_steps.empty());
    CHECK(result.checks.at(0).decision == D::Incomplete);
    CHECK(result.checks.at(0).clauses.empty());
}

TEST_CASE("The fit decision applies to each reference at each step", "[sensor1029]") {
    Trial trial(mic);
    trial.add("U2", mic);
    trial.rules[mic][P::AqueousWash] = {protected_wash};
    const auto both = trial.run({tape, wash});
    REQUIRE(both.checks.size() == 4);
    CHECK(both.checks.at(2).decision == D::Conditional);
    CHECK(both.checks.at(3).reference == "U2");
    CHECK(both.checks.at(3).decision == D::Forbidden);
    CHECK(both.allowed_steps == std::vector<Step>{tape});
    std::reverse(trial.assembly.parts.begin(), trial.assembly.parts.end());
    CHECK(trial.run({tape, wash}) == both);

    trial.assembly.parts.front().dnp = true;
    const auto single = trial.run({tape, wash});
    CHECK(single.unfitted == std::vector<std::string>{"U2"});
    CHECK(single.checks.size() == 2);
    CHECK(single.allowed_steps == std::vector<Step>{tape, wash});
    trial.assembly.parts.back().dnp = true;
    trial.qualification.clear();
    const auto none = trial.run({peel, wash});
    CHECK(none.unfitted == std::vector<std::string>{"U1", "U2"});
    CHECK(none.checks.empty());
    CHECK(none.allowed_steps.size() == 2);
}

TEST_CASE("Unproved seals and inconsistent supplier documents stop release", "[sensor1029]") {
    Trial trial(mic);
    auto& sources = trial.rules[mic][P::AqueousWash];
    sources = {protected_wash};
    Step protect = tape;
    SECTION("Documents conflict") {
        sources.push_back({"MIC-00", "5.4", D::Forbidden});
        const auto first = trial.run({protect, wash});
        CHECK(first.checks.at(1).clauses.at(0).document_id == "MIC-00");
        CHECK(first.checks.at(1).clauses.at(1) == protected_wash);
        std::reverse(sources.begin(), sources.end());
        CHECK(trial.run({protect, wash}) == first);
    }
    SECTION("The required ratings differ") {
        sources.push_back({"MIC-03", "5.4", D::Conditional, R::CoatingOnly});
    }
    SECTION("The document ID is absent") { sources.front().document_id.clear(); }
    SECTION("The clause is blank") { sources.front().clause = "  "; }
    SECTION("The clause lacks a seal class") { sources.front().required.reset(); }
    SECTION("The clause specifies an unproved class") { sources.front().required = R::Unproved; }
    SECTION("An unconditional clause specifies a seal class") { sources.front().decision = D::Allowed; }
    SECTION("The seal has no proof") { protect = apply("tape", K::FactoryTape, R::WashProof, ""); }
    SECTION("The seal has no rating") { protect = apply("plug", K::ManualSeal, R::Unproved); }
    SECTION("A coating cover claims wash protection") {
        protect = apply("cover", K::CoatingCover, R::WashProof);
    }
    const auto result = trial.run({protect, wash});
    CHECK(result.checks.at(1).decision == D::Incomplete);
    CHECK(std::find(result.allowed_steps.begin(), result.allowed_steps.end(), wash) == result.allowed_steps.end());
    CHECK(trial.run({protect, wash}) == result);
}

TEST_CASE("Keep the first conflict for each reference and all later checks", "[sensor1029]") {
    Trial trial(mic);
    trial.add("U2", sht);
    trial.rules[mic][P::AqueousWash] = {protected_wash};
    trial.rules[mic][P::Acrylic] = {{"MIC-02", "3", D::Allowed}};
    trial.rules[sht][P::AqueousWash] = {{"SHT-01", "6", D::Forbidden}};
    trial.rules[sht][P::Acrylic] = {{"SHT-01", "7", D::Advisory}};
    const Step repeat{"rinse", SensorExposure{{P::AqueousWash}}};
    const auto report = trial.run({tape, wash, peel, repeat, coat});
    REQUIRE(report.checks.size() == 10);
    REQUIRE(report.first_conflict.size() == 2);
    const auto& first = report.checks.at(report.first_conflict.at("U2"));
    CHECK(first.step_id == "wash");
    CHECK(first.clauses.at(0).clause == "6");
    CHECK(report.checks.at(report.first_conflict.at("U1")).step_id == "rinse");
    CHECK(report.checks.back().decision == D::Advisory);
    CHECK(report.allowed_steps == std::vector<Step>{tape, peel});
}

TEST_CASE("An unproved seal stops release until removal", "[sensor1029]") {
    Trial trial(mic);
    trial.rules[mic][P::AqueousWash] = {{"MIC-02", "1", D::Allowed}, {"MIC-01", "2", D::Allowed}};
    const Step unproved = apply("plug", K::FactoryTape, R::Unproved);
    const Step repeat{"repeat", SensorExposure{{P::AqueousWash}}};
    const auto report = trial.run({unproved, wash, peel, repeat});
    CHECK(report.first_conflict.at("U1") == 0);
    CHECK(report.checks.at(0).decision == D::Incomplete);
    CHECK(report.checks.at(1).decision == D::Incomplete);
    CHECK(report.checks.at(3).decision == D::Allowed);
    CHECK(report.checks.at(3).clauses.at(0).document_id == "MIC-01");
    CHECK(report.allowed_steps == std::vector<Step>{peel, repeat});
}

TEST_CASE("Reject ambiguous identities and impossible seal transitions", "[sensor1029]") {
    Trial trial(mic);
    trial.rules[mic][P::AqueousWash] = {protected_wash};
    CHECK_THROWS_AS(trial.run({{" ", SensorExposure{{P::BlowOff}}}}), std::invalid_argument);
    CHECK_THROWS_AS(trial.run({wash, wash}), std::invalid_argument);
    CHECK_THROWS_AS(trial.run({peel}), std::invalid_argument);
    CHECK_THROWS_AS(trial.run({tape, apply("again", K::FactoryTape, R::WashProof)}), std::invalid_argument);
    CHECK_THROWS_AS(trial.run({{"empty", SensorExposure{}}}), std::invalid_argument);
    trial.assembly.parts.front().reference.clear();
    CHECK_THROWS_AS(trial.run({wash}), std::invalid_argument);
    trial.assembly.parts.front().reference = "U2";
    CHECK_THROWS_AS(trial.run({tape}), std::invalid_argument);
    trial.add("U2", st);
    CHECK_THROWS_AS(trial.run({wash}), std::invalid_argument);
}
}  // namespace
