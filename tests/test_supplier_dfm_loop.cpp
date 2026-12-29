// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/supplier_dfm_loop.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <stdexcept>

namespace {

using namespace kr;
using State = DfmState;

const std::string rev1(64, 'a'), rev2(64, 'b'), rev3(64, 'c');
const DfmKey query{"north", "Q1"};
const std::string header = "supplier_id,eq_id,category,severity,x_mm,y_mm,layer,refdes,net,"
                           "submission_package_sha256,proposed_modification\r\n";
const std::string clip = "Clip legend on R12, pad \"1\"";
const std::string first = "north,Q1,silkscreen_on_pad,HOLD_BLOCKING,1.2,-2,B.SilkS,R12,," +
                          rev1 + ",\"Clip legend on R12, pad \"\"1\"\"\"\r\n";
const std::string other = "south,Q1,drill_to_copper,ADVISORY,0,0,F.Cu,,GND," + rev1 + ",\n";
const DfmDecision fix{State::FixedInCandidate, "Moved \"R12\",\nchecked pad", {}, {}, {}};

DfmEvidence evidence(const SupplierDfmLoop& loop, const DfmKey& key) {
    const auto& f = loop.current().findings.at(key);
    return {key, f.anchor, f.submission_package_sha256, loop.current().candidate_sha256,
            "inspection-41", DfmCheck::LocalRuleCheck, true, loop.history().size() + 1};
}

TEST_CASE("DFM JSON and CSV normalize to the same supplier response", "[supplier_dfm_loop]") {
    SupplierDfmLoop csv(rev1), json(rev1);
    csv.ingest_csv(header + other + first);
    json.ingest_json(R"([{"supplier_id":"north","eq_id":"Q1","category":"silkscreen_on_pad",
        "severity":"HOLD_BLOCKING","x_mm":1.2,"y_mm":-2,"layer":"B.SilkS","refdes":"R12",
        "proposed_modification":"Clip legend on R12, pad \"1\"","submission_package_sha256":")" +
        rev1 + R"("},{"supplier_id":"south","eq_id":"Q1","category":"drill_to_copper",
        "severity":"ADVISORY","x":0,"y":0,"units":"in","layer":"F.Cu","net":"GND",
        "submission_package_sha256":")" + rev1 + R"("}])");
    REQUIRE_FALSE(csv.resubmission_ready());
    REQUIRE(csv.response_json() == json.response_json());
    REQUIRE(csv.response_csv() == json.response_csv());
    for (auto* loop : {&csv, &json}) {
        loop->set_candidate(rev2);
        loop->investigate(query);
        loop->dispose(query, fix);
        loop->verify(evidence(*loop, query));
        REQUIRE(loop->resubmission_ready());
    }
    REQUIRE(csv.response_json() == json.response_json());
    REQUIRE(csv.response_csv() == json.response_csv());
    detail::JsonValue result;
    std::string error;
    REQUIRE(detail::StrictJsonParser(csv.response_json()).parse(result, error));
    REQUIRE(result.obj_val.at("resubmission_ready").bool_val);
    const auto& row = result.obj_val.at("findings").arr_val.at(0).obj_val;
    REQUIRE(row.at("state").str_val == "VERIFIED_CLOSED");
    REQUIRE(row.at("disposition").str_val == "FIXED_IN_CANDIDATE");
    REQUIRE(row.at("resolution_note").str_val == fix.resolution_note);
    REQUIRE(row.at("candidate_sha256").str_val == rev2);
    REQUIRE(row.at("proposed_modification").str_val == clip);
    const auto rows = detail::read_csv(csv.response_csv(), "response");
    REQUIRE(rows.size() == 3);
    REQUIRE(rows[0].size() == rows[1].size());
    REQUIRE(rows[1].front() == "north");
    REQUIRE(rows[1].back() == rev2);
    REQUIRE(std::count(rows[1].begin(), rows[1].end(), fix.resolution_note) == 1);
}

TEST_CASE("DFM panel frames select the repeated bottom feature on the correct copy", "[supplier_dfm_loop]") {
    const DfmFrames frames{{"left", {0, 0, 0, false}}, {"right", {100000000, 50000000, 90, true}}};
    const std::string columns = "supplier_id,eq_id,category,severity,x,y,units,layer,refdes,"
                                "feature_id,process,instance_id,submission_package_sha256\n";
    const auto left = "north,Q1,bom_polarity,HOLD_BLOCKING,100,200,mil,B.Cu,D1,pin1,smt,left," + rev1 + "\n";
    const auto right = "north,Q2,bom_polarity,HOLD_BLOCKING,94.92,47.46,mm,B.Cu,D1,pin1,smt,right," + rev1 + "\n";
    SupplierDfmLoop loop(rev1);
    REQUIRE_THROWS_AS(loop.ingest_csv(columns + left + right), std::invalid_argument);
    auto invalid = frames;
    invalid.at("right").clockwise_degrees = 45;
    REQUIRE_THROWS_AS(loop.ingest_csv(columns + left + right, invalid), std::invalid_argument);
    REQUIRE(loop.current().findings.empty());
    loop.ingest_csv(columns + right + left, frames);
    const DfmKey second{"north", "Q2"};
    const auto& anchor = loop.current().findings.at(second).anchor;
    REQUIRE(anchor.x_nm == 2540000);
    REQUIRE(anchor.y_nm == 5080000);
    REQUIRE(anchor.instance_id == "right");
    REQUIRE(anchor.feature_id == "pin1");
    REQUIRE(anchor.process == "smt");
    loop.set_candidate(rev2);
    loop.investigate(second);
    loop.dispose(second, fix);
    auto wrong = evidence(loop, query);
    wrong.key = second;
    REQUIRE_THROWS_AS(loop.verify(wrong), std::invalid_argument);
    loop.verify(evidence(loop, second));
    REQUIRE_FALSE(loop.resubmission_ready());
}

TEST_CASE("DFM closure requires an affirmative check of exactly the fresh correction", "[supplier_dfm_loop]") {
    SupplierDfmLoop loop(rev1);
    loop.ingest_csv(header + first);
    REQUIRE_THROWS_AS(loop.dispose(query, fix), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.resubmit(), std::invalid_argument);
    loop.investigate(query);
    REQUIRE_THROWS_AS(loop.investigate(query), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.dispose(query, {State::VerifiedClosed, "ok", {}, {}, {}}), std::invalid_argument);
    loop.dispose(query, fix);
    REQUIRE_THROWS_AS(loop.verify(evidence(loop, query)), std::invalid_argument);
    loop.set_candidate(rev2);
    REQUIRE(loop.current().findings.at(query).state == State::StaleResubmissionRequired);
    REQUIRE_THROWS_AS(loop.verify(evidence(loop, query)), std::invalid_argument);
    loop.reopen(query);
    loop.investigate(query);
    loop.dispose(query, fix);
    const auto proof = evidence(loop, query);
    auto reject = [&](auto change) {
        auto bad = proof;
        change(bad);
        REQUIRE_THROWS_AS(loop.verify(bad), std::invalid_argument);
        REQUIRE_FALSE(loop.resubmission_ready());
    };
    reject([](auto& p) { p.cleared = false; });
    reject([](auto& p) { p.check = DfmCheck::Unknown; });
    reject([](auto& p) { p.report_id = "  "; });
    reject([](auto& p) { p.candidate_sha256 = rev3; });
    reject([](auto& p) { p.submission_package_sha256 = rev2; });
    reject([](auto& p) { ++p.anchor.x_nm; });
    reject([](auto& p) { p.anchor.rule_id = "mask"; });
    reject([](auto& p) { p.anchor.layer = "F.SilkS"; });
    loop.verify(proof);
    REQUIRE_THROWS_AS(loop.verify(proof), std::invalid_argument);
    loop.set_candidate(std::string(64, 'B'));
    REQUIRE(loop.resubmission_ready());
    loop.set_candidate(rev3);
    REQUIRE_FALSE(loop.resubmission_ready());
    REQUIRE(loop.response_json().find("STALE_RESUBMISSION_REQUIRED") != std::string::npos);
    REQUIRE_THROWS_AS(loop.resubmit(), std::invalid_argument);
}

TEST_CASE("DFM engineering approvals bind the actual proposal and signed impedance exception", "[supplier_dfm_loop]") {
    SupplierDfmLoop loop(rev1);
    const auto copper = "north,Q1,impedance_stackup,HOLD_BLOCKING,5,6,F.Cu,,CLK," +
                        rev1 + ",Shave trace by 20 um\n";
    for (auto disposition : {State::FabricatorAutoAdjustApproved, State::WaivedWithRationale}) {
        SupplierDfmLoop review(rev1);
        review.ingest_csv(header + copper);
        review.investigate(query);
        DfmDecision d{disposition, "Reviewed impedance coupon", "eng-8", "Shave trace by 20 um", {}};
        REQUIRE_THROWS_AS(review.dispose(query, d), std::invalid_argument);
        d.signed_waiver_id = "signed-17";
        d.acknowledged_modification = "Adjust legend";
        REQUIRE_THROWS_AS(review.dispose(query, d), std::invalid_argument);
        d.acknowledged_modification = "Shave trace by 20 um";
        review.dispose(query, d);
        REQUIRE_FALSE(review.resubmission_ready());
        auto proof = evidence(review, query);
        proof.check = DfmCheck::SupplierReaudit;
        review.verify(proof);
        REQUIRE(review.resubmission_ready());
        REQUIRE(review.response_json().find("signed-17") != std::string::npos);
    }
    loop.ingest_csv(header + first);
    loop.investigate(query);
    DfmDecision d{State::FabricatorAutoAdjustApproved, " ", "eng-8", clip, {}};
    REQUIRE_THROWS_AS(loop.dispose(query, d), std::invalid_argument);
    d.resolution_note = "Legend only, marking remains readable";
    d.reviewer_id = "\t";
    REQUIRE_THROWS_AS(loop.dispose(query, d), std::invalid_argument);
    d.reviewer_id = "eng-8";
    loop.dispose(query, d);
    const auto proof = evidence(loop, query);
    loop.verify(proof);
    REQUIRE(loop.resubmission_ready());
    loop.resubmit();
    loop.ingest_csv(header + first);
    loop.investigate(query);
    loop.dispose(query, d);
    REQUIRE_THROWS_AS(loop.verify(proof), std::invalid_argument);
    REQUIRE_FALSE(loop.resubmission_ready());
    loop.verify(evidence(loop, query));
    REQUIRE(loop.resubmission_ready());
}

TEST_CASE("DFM resubmission preserves omissions and reopens renumbered recurrences", "[supplier_dfm_loop]") {
    SupplierDfmLoop loop(rev1);
    loop.ingest_csv(header + first + other);
    loop.set_candidate(rev2);
    loop.investigate(query);
    loop.dispose(query, fix);
    auto original = evidence(loop, query);
    loop.verify(original);
    loop.resubmit();
    REQUIRE(loop.history().size() == 1);
    REQUIRE(loop.history()[0].baseline_sha256 == rev1);
    REQUIRE(loop.history()[0].candidate_sha256 == rev2);
    REQUIRE(loop.history()[0].findings.at(query).state == State::VerifiedClosed);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + first), std::invalid_argument);
    const DfmKey recurrence{"north", "Q41"}, introduced{"north", "Q42"};
    const auto renamed = "north,Q41,silkscreen_on_pad,HOLD_BLOCKING,1.2,-2,B.SilkS,R12,," + rev2 + ",\n";
    const auto reassigned = "north,Q1,panel_tab,CLARIFICATION,3,4,Edge.Cuts,P1,," + rev2 + ",\n";
    REQUIRE_THROWS_AS(loop.ingest_csv(header + renamed + reassigned), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + reassigned + renamed), std::invalid_argument);
    loop.ingest_csv(header + renamed + "north,Q42,panel_tab,CLARIFICATION,3,4,Edge.Cuts,P1,," + rev2 + ",\n");
    REQUIRE(loop.current().findings.at(recurrence).state == State::Reopened);
    REQUIRE(loop.current().findings.at(recurrence).previous_eq_id == "Q1");
    REQUIRE(loop.current().findings.at(introduced).state == State::Open);
    REQUIRE(loop.current().findings.at({"south", "Q1"}).state == State::Open);
    REQUIRE(loop.response_json().find("\"change\":\"recurring\"") != std::string::npos);
    REQUIRE(loop.response_json().find("\"change\":\"new\"") != std::string::npos);
    REQUIRE(loop.response_json().find("\"change\":\"carried\"") != std::string::npos);
    loop.ingest_json("[]");
    REQUIRE_FALSE(loop.resubmission_ready());
    loop.set_candidate(rev3);
    loop.investigate(recurrence);
    loop.dispose(recurrence, fix);
    original.key = recurrence;
    REQUIRE_THROWS_AS(loop.verify(original), std::invalid_argument);
    auto proof = evidence(loop, recurrence);
    proof.check = DfmCheck::SupplierReaudit;
    loop.verify(proof);
    loop.investigate(introduced);
    loop.dispose(introduced, {State::RejectedFalsePositive, "Tab outside profile", {}, {}, {}});
    loop.verify(evidence(loop, introduced));
    loop.resubmit();
    REQUIRE(loop.history().size() == 2);
    REQUIRE(loop.history().back().baseline_sha256 == rev2);
    REQUIRE(loop.current().baseline_sha256 == rev3);
    REQUIRE(loop.resubmission_ready());
}

TEST_CASE("DFM rejects malformed reports atomically", "[supplier_dfm_loop]") {
    REQUIRE_THROWS_AS(SupplierDfmLoop("invalid"), std::invalid_argument);
    SupplierDfmLoop loop(rev1);
    REQUIRE_FALSE(loop.resubmission_ready());
    REQUIRE_THROWS_AS(loop.ingest_json("["), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_json("{}"), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_json("[{\"eq_id\":1}]"), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv("eq_id,eq_id\n"), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + first + first), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + first + "truncated"), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + first + "south,Q1,unknown,ADVISORY,0,0,F.Cu,R1,," +
                                      rev1 + ",\n"), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + "south,Q1,annular_ring,FINE,1,2,F.Cu,R1,," +
                                      rev1 + ",\n"), std::invalid_argument);
    REQUIRE_THROWS_AS(loop.ingest_csv(header + "south,Q1,solder_mask_sliver,ADVISORY,nan,0,F.Cu,R1,," +
                                      rev1 + ",\n"), std::invalid_argument);
    REQUIRE(loop.current().findings.empty());
}

}  // namespace
