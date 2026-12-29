// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/part_library_workflow.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {

using kr::PartAssets;
using kr::PartDisposition;
using kr::PartLibraryWorkflow;
using kr::PartRequest;
using kr::PartState;

std::string hash(char digit) { return std::string(64, digit); }

PartRequest request(std::string id = "R1", std::string mpn = "AB-123") {
    return {std::move(id), "designer", "Works", std::move(mpn), hash('a'), "S2", "main",
            "Board \"A\"\nrev\\1", {{"value", "10 kOhm"}, {"tolerance", "1%"}}, 2};
}

PartAssets assets() {
    return {hash('b'), hash('c'), hash('d'), hash('e'), {"1", "2"}, {"B", "A", "T", "M"},
            {{"1", "A"}, {"2", "B"}}, {{"T", "thermal"}, {"M", "mechanical"}},
            2, true, true, true, 850, 0, "Active", "compliant", "declared", ""};
}

std::string review(PartLibraryWorkflow& w, const std::string& id = "R1") {
    REQUIRE(w.check(id).empty());
    CHECK(w.record(id).state == PartState::CHECKLIST_PASSED);
    return w.begin_review(id);
}

std::string release(PartLibraryWorkflow& w, const PartRequest& r = request()) {
    REQUIRE(w.submit(r).canonical_id == r.request_id);
    w.attach(r.request_id, "author", assets());
    auto token = review(w, r.request_id);
    w.decide(r.request_id, token, "reviewer", PartDisposition::Approve);
    return token;
}

void round_trip(const PartLibraryWorkflow& w) {
    const auto json = w.to_json();
    const auto copy = PartLibraryWorkflow::from_json(json);
    CHECK(copy.to_json() == json);
    CHECK(copy.audit_sha256() == w.audit_sha256());
    CHECK(copy.catalog().size() == w.catalog().size());
}

TEST_CASE("Order codes merge without overwriting conflicting requests", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    CHECK(w.submit(request()).matches.empty());
    auto copy = request("R2", " aB_123 ");
    copy.requester = "second";
    copy.needed_by_project = "Board B";
    auto merged = w.submit(copy);
    REQUIRE(merged.matches.size() == 1);
    CHECK(merged.matches.front().same_order_code);
    CHECK(merged.canonical_id == "R1");
    CHECK(merged.conflict.empty());
    CHECK(w.record("R1").request.requester == "designer");
    CHECK(w.to_json().find("Board B") != std::string::npos);
    CHECK_THROWS_AS(w.attach("R2", "author", assets()), std::invalid_argument);
    CHECK_THROWS_AS(w.submit(copy), std::invalid_argument);

    copy.request_id = "R3";
    copy.expected_pin_count = 3;
    const auto conflict = w.submit(copy);
    CHECK_FALSE(conflict.conflict.empty());
    CHECK(w.to_json().find(conflict.conflict) != std::string::npos);
    CHECK(w.record("R1").request.expected_pin_count == 2);
    CHECK(w.catalog().empty());
    round_trip(w);
}

TEST_CASE("A released order code is reused and alternatives are surfaced", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    release(w);
    auto loaded = PartLibraryWorkflow::from_json(w.to_json());
    const auto duplicate = loaded.submit(request("R2"));
    CHECK(duplicate.canonical_id == "R1");
    CHECK(duplicate.conflict.empty());
    CHECK(loaded.catalog().size() == 1);
    for (const std::string mpn : {"AB124", "AB123X", "AB12", "ABX123"}) {
        auto r = request(mpn, mpn);
        r.parametric_fields.clear();
        const auto result = loaded.submit(r);
        REQUIRE(result.matches.size() == 1);
        CHECK(result.matches.front().similar_mpn);
        CHECK_FALSE(result.matches.front().equivalent_parameters);
        CHECK(result.canonical_id == mpn);
    }
    const auto equivalent = loaded.submit(request("R3", "XYZ98765"));
    REQUIRE(equivalent.matches.size() == 1);
    CHECK(equivalent.matches.front().equivalent_parameters);
    CHECK_FALSE(equivalent.matches.front().similar_mpn);
    auto different = request("R4", "OTHER");
    different.package_code = "S3";
    CHECK(loaded.submit(different).matches.empty());
    round_trip(loaded);
}

TEST_CASE("A request needs identity, evidence and project context", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    auto r = request();
    SECTION("citation absent") { r.datasheet_sha256.clear(); }
    SECTION("non-hex digest") { r.datasheet_sha256 = hash('g'); }
    SECTION("missing order code") { r.mpn = " - _ "; }
    SECTION("missing project") { r.needed_by_project.clear(); }
    SECTION("vertical whitespace") { r.mpn = "\v\f"; }
    SECTION("no parameter value") { r.parametric_fields["voltage"] = " "; }
    SECTION("invalid count") { r.expected_pin_count = -1; }
    CHECK_THROWS_AS(w.submit(r), std::invalid_argument);
    CHECK(w.submit(request()).matches.empty());
}

TEST_CASE("Checklist failures block review until the evidence changes", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    auto r = request();
    auto a = assets();
    SECTION("unmapped pin") { a.pin_to_pad.erase("2"); }
    SECTION("two pins on one pad") { a.pin_to_pad["2"] = "A"; }
    SECTION("wrong pin name") { a.symbol_pins[0] = "3"; }
    SECTION("duplicate pin") { a.symbol_pins[0] = "2"; }
    SECTION("duplicate pad") { a.footprint_pads.push_back("A"); }
    SECTION("unknown pad") { a.pin_to_pad["1"] = "Z"; }
    SECTION("dangling pad") { a.pad_anchors.erase("M"); }
    SECTION("unknown anchor") { a.pad_anchors["T"] = "ignored"; }
    SECTION("signal pad tagged as anchor") { a.pad_anchors["A"] = "thermal"; }
    SECTION("no pins") { a.symbol_pins.clear(); a.pin_to_pad.clear(); }
    SECTION("blank pad") { a.footprint_pads[0] = " "; a.pin_to_pad["2"] = " "; }
    SECTION("datasheet mismatch") { a.datasheet_pin_count = 3; }
    SECTION("request mismatch") { r.expected_pin_count = 4; }
    SECTION("no symbol") { a.symbol_sha256.clear(); }
    SECTION("bad footprint hash") { a.footprint_sha256 = hash('x'); }
    SECTION("missing model") { a.model3d_sha256.clear(); }
    SECTION("bad map hash") { a.pin_map_sha256.pop_back(); }
    SECTION("missing courtyard") { a.ipc7351_courtyard = false; }
    SECTION("missing silk") { a.silkscreen = false; }
    SECTION("missing marker") { a.pin1_indicator = false; }
    SECTION("no height") { a.body_height_um = 0; }
    SECTION("unbound orientation") { a.orientation_degrees = -1; }
    SECTION("invalid angle") { a.orientation_degrees = 360; }
    SECTION("missing lifecycle") { a.lifecycle.clear(); }
    SECTION("unknown lifecycle") { a.lifecycle = "unknown"; }
    SECTION("combined retirement label") { a.lifecycle = "EOL/obsolete"; }
    SECTION("obsolete") { a.lifecycle = "Obsolete "; }
    SECTION("end of life") { a.lifecycle = "end-of-life"; }
    SECTION("EOL cannot be waived") { a.lifecycle = "eOl"; a.exemption_reason = "legacy"; }
    SECTION("missing declaration") { a.reach = " "; }
    SECTION("missing rationale") { a.rohs = "Exempt"; a.exemption_reason = "\t"; }
    w.submit(r);
    w.attach("R1", "author", a);
    CHECK_FALSE(w.check("R1").empty());
    CHECK(w.record("R1").state == PartState::ASSETS_ATTACHED);
    CHECK_THROWS_AS(w.begin_review("R1"), std::invalid_argument);
    CHECK(w.catalog().empty());
    round_trip(w);
}

TEST_CASE("Only a current independent decision promotes the checked evidence", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    w.submit(request());
    CHECK(w.record("R1").state == PartState::DUPLICATE_CHECKED);
    CHECK_THROWS_AS(w.check("R1"), std::invalid_argument);
    CHECK_THROWS_AS(w.attach("R1", "", assets()), std::invalid_argument);
    CHECK_THROWS_AS(w.attach("R1", "author", assets(), " "), std::invalid_argument);
    auto a = assets();
    a.reach = "exempt";
    a.exemption_reason = "research sample";
    w.attach("R1", "author", a);
    CHECK_THROWS_AS(w.begin_review("R1"), std::invalid_argument);
    CHECK_THROWS_AS(w.decide("R1", w.record("R1").review_sha256, "peer", PartDisposition::Approve),
                    std::invalid_argument);
    const auto token = review(w);
    CHECK(w.record("R1").state == PartState::IN_REVIEW);
    CHECK_THROWS_AS(w.decide("R1", token, "author", PartDisposition::Approve), std::invalid_argument);
    CHECK_THROWS_AS(w.decide("R1", token, " Author ", PartDisposition::Reject, "redo"), std::invalid_argument);
    CHECK_THROWS_AS(w.decide("R1", token, " ", PartDisposition::Approve), std::invalid_argument);
    CHECK_THROWS_AS(w.decide("R1", token, "peer", PartDisposition::Approve, "", "R2"), std::invalid_argument);
    CHECK(w.catalog().empty());
    w.decide("R1", token, "peer", PartDisposition::Approve);
    CHECK(w.record("R1").state == PartState::APPROVED_RELEASED);
    const auto& p = w.catalog().at("R1");
    CHECK(p.review_sha256 == token);
    CHECK(p.revision == 1);
    CHECK(p.reviewer_id == "peer");
    CHECK(p.target_library == "main");
    CHECK(p.package_code == "S2");
    CHECK_THROWS_AS(w.decide("R1", token, "peer", PartDisposition::Reject, "late"), std::invalid_argument);
    const auto before = w.to_json();
    std::reverse(a.symbol_pins.begin(), a.symbol_pins.end());
    w.attach("R1", "author", a);
    CHECK(w.to_json() == before);
    round_trip(w);
}

TEST_CASE("Every changed asset or package withdraws the release and invalidates old votes", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    const auto old = release(w);
    auto a = assets();
    std::string package;
    SECTION("symbol") { a.symbol_sha256 = hash('1'); }
    SECTION("footprint") { a.footprint_sha256 = hash('2'); }
    SECTION("3D") { a.model3d_sha256 = hash('3'); }
    SECTION("map") { a.pin_map_sha256 = hash('4'); }
    SECTION("mapping evidence") { std::swap(a.pin_to_pad["1"], a.pin_to_pad["2"]); }
    SECTION("height") { ++a.body_height_um; }
    SECTION("package") { package = "S2B"; }
    w.attach("R1", "author", a, package);
    CHECK(w.record("R1").state == PartState::ASSETS_ATTACHED);
    CHECK(w.record("R1").reviewer_id.empty());
    CHECK(w.catalog().empty());
    const auto next = review(w);
    CHECK(next != old);
    CHECK_THROWS_AS(w.decide("R1", old, "peer", PartDisposition::Approve), std::invalid_argument);
    w.attach("R1", "author", assets(), "S2");
    CHECK_THROWS_AS(w.decide("R1", next, "peer", PartDisposition::Approve), std::invalid_argument);
    const auto restored = review(w);
    CHECK(restored != old);
    w.decide("R1", restored, "peer", PartDisposition::Approve);
    CHECK(w.catalog().at("R1").revision == 3);
    CHECK(w.to_json().find(old) != std::string::npos);
    round_trip(w);
}

TEST_CASE("Rework retains its reason and requires resubmission", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    w.submit(request());
    w.attach("R1", "author", assets());
    const auto token = review(w);
    CHECK_THROWS_AS(w.decide("R1", token, "peer", PartDisposition::Reject, " "), std::invalid_argument);
    w.decide("R1", token, "peer", PartDisposition::Reject, "Confirm orientation");
    CHECK(w.record("R1").state == PartState::REJECTED_REWORK);
    CHECK(w.record("R1").reason == "Confirm orientation");
    CHECK_THROWS_AS(w.begin_review("R1"), std::invalid_argument);
    w.attach("R1", "author", assets());
    auto current = review(w);
    CHECK(current != token);
    w.decide("R1", current, "peer", PartDisposition::Approve);
    auto altered = w.to_json();
    const auto pos = altered.find("Confirm orientation");
    REQUIRE(pos != std::string::npos);
    altered.replace(pos, 7, "Changed");
    CHECK_THROWS_AS(PartLibraryWorkflow::from_json(altered), std::invalid_argument);
    round_trip(w);
}

TEST_CASE("Supersession points to a different current release", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    std::string token;
    SECTION("existing release") { token = release(w); }
    SECTION("during review") {
        w.submit(request());
        w.attach("R1", "author", assets());
        token = review(w);
    }
    CHECK_THROWS_AS(w.decide("R1", token, "peer", PartDisposition::Deprecate, "old", "R1"), std::invalid_argument);
    CHECK_THROWS_AS(w.decide("R1", token, "peer", PartDisposition::Deprecate, "old", "R2"), std::invalid_argument);
    release(w, request("R2", "NEXT"));
    w.decide("R1", token, "peer", PartDisposition::Deprecate, "outdated", "R2");
    CHECK(w.record("R1").state == PartState::DEPRECATED_SUPERSEDED);
    CHECK(w.record("R1").replacement_id == "R2");
    CHECK_FALSE(w.catalog().contains("R1"));
    CHECK(w.catalog().contains("R2"));
    CHECK_THROWS_AS(w.attach("R1", "author", assets()), std::invalid_argument);
    CHECK(w.submit(request("R3")).conflict == "Superseded by R2");
    round_trip(w);
}

TEST_CASE("Supersession accepts the current catalog entry as input", "[part_library_workflow]") {
    PartLibraryWorkflow w;
    release(w);
    release(w, request("R2", "NEXT"));
    const auto& old = w.catalog().at("R1");
    w.decide(old.request_id, old.review_sha256, old.reviewer_id, PartDisposition::Deprecate,
             old.mpn, w.catalog().at("R2").request_id);
    CHECK(w.record("R1").reviewer_id == "reviewer");
    CHECK(w.record("R1").reason == "AB-123");
    round_trip(w);
}

TEST_CASE("Policy cannot be relaxed by the saved workflow", "[part_library_workflow]") {
    PartLibraryWorkflow w(false);
    w.submit(request());
    w.attach("R1", "author", assets());
    w.decide("R1", review(w), "author", PartDisposition::Approve);
    const auto json = w.to_json();
    CHECK_THROWS_AS(PartLibraryWorkflow::from_json(json), std::invalid_argument);
    CHECK(PartLibraryWorkflow::from_json(json, false).to_json() == json);
}

TEST_CASE("Canonical JSON replays the evidence instead of trusting saved states", "[part_library_workflow]") {
    PartLibraryWorkflow w, second;
    release(w);
    release(second);
    const auto json = w.to_json();
    CHECK(second.to_json() == json);
    round_trip(w);
    const auto tamper = [&](const std::string& old, const std::string& replacement) {
        auto altered = json;
        const auto pos = altered.rfind(old);
        REQUIRE(pos != std::string::npos);
        altered.replace(pos, old.size(), replacement);
        CHECK_THROWS_AS(PartLibraryWorkflow::from_json(altered), std::invalid_argument);
    };
    tamper(hash('b'), hash('f'));
    tamper("APPROVED_RELEASED", "IN_REVIEW");
    tamper("begin_review", "skip");
    tamper("\"body_height_um\":850", "\"body_height_um\":4294967296");
    tamper("\"silkscreen\":true", "\"silkscreen\":false");
    tamper("\"reviewer_id\":\"reviewer\"", "\"reviewer_id\":\"fake\"");
    CHECK_THROWS_AS(PartLibraryWorkflow::from_json("{}"), std::invalid_argument);
    CHECK_THROWS_AS(PartLibraryWorkflow::from_json(json + "]"), std::invalid_argument);
}

}  // namespace
