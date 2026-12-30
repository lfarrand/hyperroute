// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/input_sha256.hpp"
#include "kr/verification_scorecard.hpp"
#include "strict_json.hpp"

#include <stdexcept>

namespace {
using namespace kr;
using Aggregator = VerificationScorecardAggregator;

std::string report(const VerificationSnapshot& s, const std::string& domain,
                   const std::string& status = "SIGNED", int checks = 1) {
    return R"({"schema_version":1,"verified":true,"domain":")" + domain +
           R"(","board_id":")" + s.active.board_id + R"(","artifact_variant_id":")" + s.active.variant_id +
           R"(","artifact_board_sha256":")" + s.active.board_sha256 + R"(","job_id":")" + s.job_id +
           R"(","status":")" + status + R"(","check_count":)" + std::to_string(checks) +
           R"(,"metric":"0.0100","unit":"µV","age":"2 min","source_report":"review","evidence_link":"reports/a.html#pin"})";
}

VerificationSnapshot fixture() {
    VerificationSnapshot s;
    s.active = {"controller", "rev-A", input_sha256("track=0")};
    s.job_id = "job-1";
    s.release_approval = s.active;
    for (const auto& name : s.required) s.evidence_json[name] = report(s, name);
    return s;
}

void replace(std::string& value, const std::string& from, const std::string& to) {
    const auto pos = value.find(from);
    REQUIRE(pos != std::string::npos);
    value.replace(pos, from.size(), to);
}

detail::JsonValue parse(const std::string& json) {
    detail::JsonValue result;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(result, error));
    return result;
}

TEST_CASE("Automatic verification cannot clear manual release holds", "[verification_scorecard]") {
    auto in = fixture();
    const auto approved = Aggregator::aggregate(in);
    CHECK(approved.live_snapshot.release_status == "RELEASE_APPROVED");
    CHECK(approved.live_snapshot.blocking_reasons.empty());
    CHECK(approved.html().find("RELEASE APPROVED") != std::string::npos);
    CHECK(parse(approved.json()).obj_val.at("baseline_snapshot").kind == detail::JsonValue::Kind::Null);
    in.manual_holds = {"Missing hardware signoff", "Review assembly", ""};
    const auto card = Aggregator::aggregate(in);
    const auto& live = card.live_snapshot;
    CHECK(live.count() == "7/7 GATES");
    CHECK(live.auto_status == "ALL_AUTO_GATES_SIGNED");
    CHECK(live.release_status == "RELEASE_ON_HOLD");
    CHECK(live.banner == "DESIGN SIGNED — RELEASE ON HOLD");
    CHECK(live.blocking_reasons == std::vector<std::string>{"Missing hardware signoff", "Review assembly", "Open manual review"});
    for (bool expanded : {false, true}) {
        const auto html = card.html(expanded);
        const auto drawer = html.find(expanded ? "<details open>" : "<details>");
        REQUIRE(drawer != std::string::npos);
        CHECK(html.find(live.banner) < drawer);
        CHECK(html.find("Missing hardware signoff") < drawer);
        CHECK(html.find("RELEASE APPROVED") == std::string::npos);
        CHECK(html.find("Review assembly") != std::string::npos);
    }
    CHECK(card.text().find(live.banner) != std::string::npos);
    const auto baseline = fixture();
    const auto comparison = Aggregator::aggregate(in, &baseline).html(true);
    CHECK(comparison.find(live.banner) < comparison.find("<details open>"));
    CHECK(comparison.find("RELEASE APPROVED") == std::string::npos);
    const auto doc = parse(card.json());
    CHECK(doc.obj_val.at("schema_version").int_val == 1);
    const auto& summary = doc.obj_val.at("live_snapshot").obj_val;
    CHECK(summary.at("current_signed_required_gates").int_val == 7);
    CHECK(summary.at("total_required_gates").int_val == 7);
    const auto& row = summary.at("gates").arr_val.at(0).obj_val;
    CHECK(row.at("status").str_val == "SIGNED");
    CHECK(row.at("icon").str_val == "✓");
    CHECK(row.at("metric").str_val == "0.0100");
    CHECK(row.at("unit").str_val == "µV");
    CHECK(row.at("age").str_val == "2 min");
    CHECK(row.at("source_report").str_val == "review");
    CHECK(row.at("evidence_link").str_val == "reports/a.html#pin");
    in.manual_holds.clear();
    in.release_approval.reset();
    const auto missing = Aggregator::aggregate(in);
    CHECK(missing.live_snapshot.blocking_reasons.at(0) == "Release decision unavailable");
    CHECK(missing.live_snapshot.release_status == "RELEASE_ON_HOLD");
}

TEST_CASE("One byte of board input invalidates every artifact and approval", "[verification_scorecard]") {
    auto in = fixture();
    const auto prior = in.active.board_sha256;
    in.active.board_sha256 = input_sha256("track=1");
    auto card = Aggregator::aggregate(in);
    CHECK(card.live_snapshot.count() == "0/7 GATES");
    CHECK(card.live_snapshot.auto_status == "AUTO_GATES_INCOMPLETE");
    CHECK(card.live_snapshot.release_status == "RELEASE_ON_HOLD");
    for (const auto& g : card.live_snapshot.gates) {
        CHECK(g.status == "STALE");
        CHECK(g.warning == "Shown board " + in.active.board_sha256.substr(0, 12) + " differs from " +
                           g.domain + " artifact " + prior + " — re-run required");
        CHECK(card.html().find(g.warning) != std::string::npos);
        CHECK(card.text().find(g.warning) != std::string::npos);
    }
    CHECK(card.html().find(in.active.board_sha256) != std::string::npos);
    CHECK(card.html().find(card.live_snapshot.gates.front().warning) < card.html().find("<details>"));
    for (const auto& name : in.required) in.evidence_json[name] = report(in, name);
    card = Aggregator::aggregate(in);
    CHECK(card.live_snapshot.count() == "7/7 GATES");
    CHECK(card.live_snapshot.blocking_reasons.at(0) == "Release approval belongs to another revision");
    in.evidence_json["BOM_STOCK"] = report(fixture(), "BOM_STOCK");
    CHECK(Aggregator::aggregate(in).live_snapshot.count() == "6/7 GATES");
}

TEST_CASE("Late reports are assessed against the active board, variant and job on each delivery", "[verification_scorecard]") {
    auto in = fixture();
    auto other = in;
    other.active.variant_id = "rev-B";
    in.evidence_json["BOM_STOCK"] = report(other, "BOM_STOCK");
    auto card = Aggregator::aggregate(in);
    CHECK(card.live_snapshot.count() == "6/7 GATES");
    CHECK(card.live_snapshot.gates.front().status == "FOREIGN_VARIANT");
    CHECK_FALSE(card.live_snapshot.gates.front().warning.empty());
    in.active = other.active;
    CHECK(Aggregator::aggregate(in).live_snapshot.count() == "1/7 GATES");
    in.active = fixture().active;
    CHECK(Aggregator::aggregate(in).json() == card.json());
    other.active = in.active;
    other.active.board_id = "other";
    in.evidence_json["BOM_STOCK"] = report(other, "BOM_STOCK");
    CHECK(Aggregator::aggregate(in).live_snapshot.gates.front().status == "FOREIGN_VARIANT");
    other.active = in.active;
    other.job_id = "old";
    in.evidence_json["BOM_STOCK"] = report(other, "BOM_STOCK");
    CHECK(Aggregator::aggregate(in).live_snapshot.gates.front().reason == "Different job");
}

TEST_CASE("Missing, skipped, failed, unrun and empty gates remain distinct", "[verification_scorecard]") {
    auto in = fixture();
    in.evidence_json.erase("BOM_STOCK");
    in.evidence_json["EM_SI"] = report(in, "EM_SI", "SKIPPED", 0);
    in.evidence_json["SPICE"] = report(in, "SPICE", "FAIL");
    in.evidence_json["ERC_DRC_PARITY"] = report(in, "ERC_DRC_PARITY", "UNASSESSED", 0);
    in.evidence_json["DFM_DFA_CPL_AUDIT"] = report(in, "DFM_DFA_CPL_AUDIT", "SIGNED", 0);
    const auto card = Aggregator::aggregate(in);
    CHECK(card.live_snapshot.count() == "2/7 GATES");
    const auto& rows = card.live_snapshot.gates;
    CHECK(rows.at(0).reason == "Missing report");
    CHECK(rows.at(1).status == "SKIPPED");
    CHECK(rows.at(2).status == "FAIL");
    CHECK(rows.at(3).reason == "Not run");
    CHECK(rows.at(4).reason == "Empty group");
    CHECK(card.live_snapshot.blocking_reasons.size() == 5);
    CHECK(card.live_snapshot.blocking_reasons.at(2) == "SPICE: Failed");
    CHECK(parse(card.json()).obj_val.at("live_snapshot").obj_val.at("gates").arr_val.size() == 7);
    in.required.clear();
    const auto empty = Aggregator::aggregate(in);
    CHECK(empty.live_snapshot.count() == "0/0 GATES");
    CHECK(empty.live_snapshot.release_status == "RELEASE_ON_HOLD");
    CHECK(empty.live_snapshot.auto_status == "AUTO_GATES_INCOMPLETE");
    CHECK(empty.text().find("(optional)") != std::string::npos);
}

TEST_CASE("Evidence fails closed on invalid schema, identity, type or domain", "[verification_scorecard]") {
    auto in = fixture();
    auto& slot = in.evidence_json.at("BOM_STOCK");
    const auto invalid = [&](const std::string& reason) {
        const auto card = Aggregator::aggregate(in);
        CHECK(card.live_snapshot.gates.at(0).reason == reason);
        CHECK(card.live_snapshot.gates.at(0).status == "UNASSESSED");
        CHECK(card.live_snapshot.count() == "6/7 GATES");
    };
    replace(slot, "true", "false");
    invalid("Unverified report");
    slot = report(in, "SPICE");
    invalid("Unverified report");
    slot = report(in, "BOM_STOCK", "PASS");
    invalid("Invalid result");
    slot = report(in, "BOM_STOCK", "SIGNED", -1);
    invalid("Invalid result");
    slot = report(in, "BOM_STOCK");
    replace(slot, "version\":1", "version\":2");
    invalid("Unverified report");
    slot = report(in, "BOM_STOCK");
    replace(slot, in.active.board_sha256, std::string(64, 'z'));
    invalid("Invalid board identity");
    slot = R"({"verified":true,"verified":false})";
    invalid("Invalid evidence JSON");
    slot = report(in, "BOM_STOCK");
    replace(slot, R"("0.0100")", "null");
    invalid("Invalid result");
    slot = report(in, "BOM_STOCK");
    replace(slot, R"("µV")", "false");
    invalid("Invalid result");
    slot = "{}";
    invalid("Invalid board identity");
    in.evidence_json["UNKNOWN"] = "{}";
    CHECK_THROWS_AS(Aggregator::aggregate(in), std::invalid_argument);
}

TEST_CASE("Comparing revisions keeps live holds and denominators independent", "[verification_scorecard]") {
    auto baseline = fixture();
    auto live = baseline;
    baseline.evidence_json["EM_SI"] = report(baseline, "EM_SI", "FAIL");
    live.evidence_json["SPICE"] = report(live, "SPICE", "FAIL");
    auto old = live;
    old.active.board_sha256 = input_sha256("old");
    live.evidence_json["THERMAL_DC"] = report(old, "THERMAL_DC");
    live.manual_holds = {"Hardware review"};
    live.evidence_json["FIRMWARE"] = report(live, "FIRMWARE");
    const auto before = Aggregator::aggregate(live).json();
    const auto card = Aggregator::aggregate(live, &baseline);
    CHECK(card.live_snapshot.count() == "5/7 GATES");
    REQUIRE(card.baseline_snapshot.has_value());
    CHECK(card.baseline_snapshot->count() == "6/7 GATES");
    CHECK(card.deltas.at("EM_SI") == "improved");
    CHECK(card.deltas.at("SPICE") == "regressed");
    CHECK(card.deltas.at("THERMAL_DC") == "newly_stale");
    CHECK(card.deltas.at("BOM_STOCK") == "unchanged");
    CHECK(card.deltas.at("FIRMWARE") == "improved");
    const auto html = card.html(true);
    CHECK(html.find("Hardware review") < html.find("<details open>"));
    CHECK(html.find("type=\"checkbox\"") != std::string::npos);
    CHECK(html.find("Baseline Brief · 6/7 GATES → Current Live · 5/7 GATES") != std::string::npos);
    CHECK(html.find("SIGNED → STALE") != std::string::npos);
    CHECK(card.text().find("newly_stale") != std::string::npos);
    CHECK(parse(card.json()).obj_val.at("deltas").obj_val.at("SPICE").str_val == "regressed");
    CHECK(card.json() == Aggregator::aggregate(live, &baseline).json());
    CHECK(Aggregator::aggregate(live).json() == before);
    live.required.insert("FIRMWARE");
    CHECK(Aggregator::aggregate(live).live_snapshot.count() == "6/8 GATES");
    CHECK(Aggregator::aggregate(baseline, &live).live_snapshot.gates.size() == 8);
    live.evidence_json.erase("EM_SI");
    CHECK(Aggregator::aggregate(live, &baseline).deltas.at("EM_SI") == "unchanged");
}

TEST_CASE("The scorecard escapes all report and checklist text and restricts navigation", "[verification_scorecard]") {
    auto in = fixture();
    in.manual_holds = {"<script>\n\"&'\\</script>"};
    replace(in.evidence_json["SPICE"], "review", "<img src=x>");
    replace(in.evidence_json["SPICE"], "reports/a.html#pin", "javascript:alert(1)");
    replace(in.evidence_json["BOM_STOCK"], "reports/a.html#pin", "//host/file");
    replace(in.evidence_json["EM_SI"], "reports/a.html#pin", "../private");
    const auto card = Aggregator::aggregate(in);
    CHECK(parse(card.json()).obj_val.at("live_snapshot").obj_val.at("blocking_reasons").arr_val.front().str_val ==
          in.manual_holds.front());
    const auto html = card.html();
    CHECK(html.find("<script>") == std::string::npos);
    CHECK(html.find("<img") == std::string::npos);
    CHECK(html.find("&lt;img src=x&gt;") != std::string::npos);
    CHECK(html.find("&quot;&amp;&#39;") != std::string::npos);
    CHECK(html.find("href=\"javascript:") == std::string::npos);
    CHECK(html.find("href=\"//") == std::string::npos);
    CHECK(html.find("href=\"../") == std::string::npos);
    for (const auto token : {"href=\"reports/a.html#pin\"", "aria-live=\"polite\"", "role=\"status\"",
                             "aria-hidden=\"true\"", "focus-visible", "tabular-nums", "12px", "forced-colors: active",
                             "prefers-contrast: more", "prefers-color-scheme: dark", "prefers-color-scheme: light",
                             "prefers-reduced-motion: reduce", "overflow-wrap:anywhere", "✓", "SIGNED"}) {
        CAPTURE(token);
        CHECK(html.find(token) != std::string::npos);
    }
}
}  // namespace
