// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/input_sha256.hpp"
#include "kr/plm_bom_reconcile.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {

using Snapshot = kr::PlmBomSnapshot;
using Review = kr::PlmBomReconciler;
using Json = kr::detail::JsonValue;

kr::PlmBomLine part(std::string id, std::string ref) {
    return {id, "part-" + id, "A", "1k", "Maker", "M1", {"Alt-1"}, {ref},
            1, "standard", false, 125000, 7, "active"};
}

Json manifest(const kr::PlmBomHandoff& order) {
    Json root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(order.manifest_json).parse(root, error));
    REQUIRE(root.obj_val.at("ready_for_plm_import").bool_val == order.ready_for_plm_import);
    return root;
}

const Json& line(const Json& root, std::size_t index) {
    return root.obj_val.at("lines").arr_val.at(index);
}

kr::PlmConflictAcknowledgement decision(const Json& root, std::size_t index, std::string choice) {
    const auto& row = line(root, index).obj_val;
    return {row.at("line_id").str_val, row.at("conflict_sha256").str_val, choice, "reviewer-7", 1};
}

TEST_CASE("PLM snapshots round-trip exact fields and bind the original bytes", "[plm_bom]") {
    auto a = part("a", "R1");
    a.manufacturer = "A, \"Q\"";
    a.aml = {"B\\2", "A,\"1\""};
    a.refdes = {"R2", "R1"};
    a.quantity = 2;
    a.unit_cost_micros = 9007199254740993LL;
    auto b = part("b", "R3");
    b.aml.clear();
    b.variant.clear();
    b.dnp = true;
    const Snapshot original("1", {b, a});
    const auto csv = original.csv();
    const auto json = original.json() + " ";
    const auto from_csv = Snapshot::from_csv(csv);
    const auto from_json = Snapshot::from_json(json);
    REQUIRE(from_csv.json() == original.json());
    REQUIRE(from_json.csv() == csv);
    REQUIRE(from_json.lines() == from_csv.lines());
    REQUIRE(from_json.lines().at("a").unit_cost_micros == a.unit_cost_micros);
    REQUIRE(from_csv.sha256() == kr::input_sha256(csv));
    REQUIRE(from_json.sha256() == kr::input_sha256(json));
    std::reverse(a.refdes.begin(), a.refdes.end());
    std::reverse(a.aml.begin(), a.aml.end());
    const Snapshot sorted("1", {a, b});
    REQUIRE(sorted.json() == original.json());
    REQUIRE(sorted.sha256() == original.sha256());
    const auto order = Review(original, from_csv, from_json).handoff();
    REQUIRE(order.ready_for_plm_import);
    REQUIRE(kr::detail::read_csv(order.redlines_csv, "redlines").size() == 1);
    const auto root = manifest(order);
    REQUIRE(root.obj_val.at("approved_baseline").obj_val.at("sha256").str_val == original.sha256());
    REQUIRE(root.obj_val.at("plm_released_export").obj_val.at("sha256").str_val == from_csv.sha256());
    REQUIRE(root.obj_val.at("engineering_candidate").obj_val.at("sha256").str_val == from_json.sha256());
    REQUIRE(line(root, 0).obj_val.at("action").str_val == "NO_CHANGE");
    const Snapshot empty("1", {});
    REQUIRE(Snapshot::from_csv(empty.csv()).json() == empty.json());
    REQUIRE(Snapshot::from_json(empty.json()).csv() == empty.csv());
}

TEST_CASE("PLM clean changes retain identity and report the fitted cost and longest lead", "[plm_bom]") {
    auto a = part("a", "R1");
    auto b = part("b", "R2");
    auto c = part("c", "R3");
    auto d = part("d", "R4");
    auto e = part("e", "R5");
    auto f = part("f", "R6");
    auto g = part("g", "R7");
    const Snapshot base("1", {a, b, c, d, e, g});
    a.ipn = "renamed";
    a.revision = "B";
    a.value = "2k";
    b.refdes.push_back("R8");
    b.quantity = 2;
    c.aml.push_back("Alt-2");
    c.mpn = "M2";
    d.dnp = true;
    d.lead_time_days = 90;
    f.unit_cost_micros = 150000;
    f.lead_time_days = 11;
    g.refdes = {"R9"};
    const Snapshot candidate("2", {f, g, d, c, b, a});
    const auto order = Review(base, base, candidate).handoff();
    REQUIRE(order.ready_for_plm_import);
    const auto root = manifest(order);
    REQUIRE(root.obj_val.at("cost_delta_micros").int_val == 25000);
    REQUIRE(root.obj_val.at("lead_time_delta_days").int_val == 4);
    const auto rows = kr::detail::read_csv(order.redlines_csv, "redlines");
    REQUIRE(rows.size() == 8);
    REQUIRE(rows[1][0] == "a");
    REQUIRE(rows[1][1] == "REVISE_REV");
    REQUIRE(rows[1][4] == "B");
    REQUIRE(rows[1][8] == R"(["ipn","revision","value"])");
    REQUIRE(rows[2][1] == "REVISE_QTY");
    REQUIRE(rows[2][7] == "1");
    REQUIRE(rows[3][1] == "UPDATE_AML");
    REQUIRE(rows[4][8] == R"(["dnp","lead_time_days"])");
    REQUIRE(rows[5][1] == "REMOVE");
    REQUIRE(rows[5][7] == "-1");
    REQUIRE(rows[6][1] == "ADD");
    REQUIRE(rows[7][8] == R"(["refdes"])");
    const auto reordered = Review(base, base, Snapshot("2", {a, b, c, d, f, g})).handoff();
    REQUIRE(reordered.manifest_json == order.manifest_json);
    REQUIRE(reordered.redlines_csv == order.redlines_csv);
    const auto imported = Review(base, Snapshot("1", {a, b, c, d, f, g}), candidate).handoff();
    REQUIRE(imported.ready_for_plm_import);
    REQUIRE(kr::detail::read_csv(imported.redlines_csv, "redlines").size() == 1);
}

TEST_CASE("PLM conflicts require every decision and cannot replay revoked approval", "[plm_bom]") {
    auto a = part("a", "R1");
    auto b = part("b", "R2");
    auto c = part("c", "R3");
    const Snapshot base("1", {a, b, c});
    auto production = a;
    production.refdes.push_back("R4");
    production.quantity = 2;
    auto alternate = b;
    alternate.aml = {"new"};
    const Snapshot released("1", {production, alternate, c});
    a.refdes = {"R1", "R5", "R6"};
    a.quantity = 3;
    c.revision = "B";
    const Snapshot candidate("2", {a, b, c});
    Review review(base, released, candidate);
    const auto held = review.handoff();
    REQUIRE_FALSE(held.ready_for_plm_import);
    const auto root = manifest(held);
    REQUIRE(line(root, 0).obj_val.at("conflict").str_val == "CONCURRENT_CONFLICT");
    REQUIRE(line(root, 1).obj_val.at("action").str_val == "CONFLICT_HOLD");
    REQUIRE(line(root, 2).obj_val.at("action").str_val == "REVISE_REV");
    REQUIRE(root.obj_val.at("cost_delta_micros").kind == Json::Kind::Null);
    auto first = decision(root, 0, "USE_ENGINEERING");
    auto second = decision(root, 1, "KEEP_PLM");
    auto invalid = first;
    invalid.reviewer_id = " ";
    REQUIRE_THROWS_AS(review.acknowledge(invalid), std::invalid_argument);
    invalid = first;
    invalid.resolution.clear();
    REQUIRE_THROWS_AS(review.acknowledge(invalid), std::invalid_argument);
    invalid = first;
    invalid.conflict_sha256 = second.conflict_sha256;
    REQUIRE_THROWS_AS(review.acknowledge(invalid), std::invalid_argument);
    Review stale(base, released, Snapshot("3", {a, b, c}));
    REQUIRE_THROWS_AS(stale.acknowledge(first), std::invalid_argument);
    const auto record = R"({"line_id":"a","conflict_sha256":")" + first.conflict_sha256 +
        R"(","resolution":"USE_ENGINEERING","reviewer_id":"reviewer-7","sequence":1})";
    const auto batch = "[" + record + "]";
    REQUIRE_THROWS_AS(review.import_acknowledgements("[" + record + ",{}]"), std::invalid_argument);
    REQUIRE_THROWS_AS(review.import_acknowledgements("[" + record + "," + record + "]"),
                      std::invalid_argument);
    REQUIRE(review.handoff().manifest_json == held.manifest_json);
    review.import_acknowledgements(batch);
    const auto partial = review.handoff();
    REQUIRE_FALSE(partial.ready_for_plm_import);
    review.import_acknowledgements(batch);
    REQUIRE(review.handoff().manifest_json == partial.manifest_json);
    review.acknowledge(second);
    const auto ready = review.handoff();
    REQUIRE(ready.ready_for_plm_import);
    const auto resolved = manifest(ready);
    REQUIRE(resolved.obj_val.at("conflict_acknowledgements").arr_val.size() == 2);
    REQUIRE(line(resolved, 0).obj_val.at("quantity_delta").int_val == 1);
    REQUIRE(line(resolved, 1).obj_val.at("action").str_val == "NO_CHANGE");
    REQUIRE(line(resolved, 1).obj_val.at("resolved_line").obj_val.at("aml").arr_val[0].str_val == "new");
    REQUIRE(resolved.obj_val.at("cost_delta_micros").int_val == 125000);
    Review reverse(base, released, candidate);
    reverse.acknowledge(second);
    reverse.acknowledge(first);
    REQUIRE(reverse.handoff().manifest_json == ready.manifest_json);
    auto revoke = first;
    revoke.resolution = "REVOKE";
    REQUIRE_THROWS_AS(review.acknowledge(revoke), std::invalid_argument);
    ++revoke.sequence;
    review.acknowledge(revoke);
    REQUIRE_THROWS_AS(review.import_acknowledgements(batch), std::invalid_argument);
    const auto revoked = review.handoff();
    REQUIRE_FALSE(revoked.ready_for_plm_import);
    REQUIRE(line(manifest(revoked), 0).obj_val.at("approval_state").str_val == "REVOKED");
}

TEST_CASE("PLM competing additions and removals require a consistent resolved assembly", "[plm_bom]") {
    auto a = part("a", "R1");
    auto b = part("b", "R2");
    const Snapshot base("1", {a, b});
    a.revision = "P";
    const Snapshot released("1", {a, part("c", "R3")});
    const Snapshot candidate("2", {b, part("d", "R3")});
    Review review(base, released, candidate);
    const auto root = manifest(review.handoff());
    REQUIRE(line(root, 0).obj_val.at("action").str_val == "CONFLICT_HOLD");
    REQUIRE(line(root, 1).obj_val.at("action").str_val == "CONFLICT_HOLD");
    REQUIRE(line(root, 2).obj_val.at("action").str_val == "CONFLICT_HOLD");
    review.acknowledge(decision(root, 0, "USE_ENGINEERING"));
    review.acknowledge(decision(root, 1, "KEEP_PLM"));
    review.acknowledge(decision(root, 2, "KEEP_PLM"));
    REQUIRE_FALSE(review.handoff().ready_for_plm_import);
    REQUIRE(manifest(review.handoff()).obj_val.at("duplicate_refdes").bool_val);
    auto replace = decision(root, 2, "USE_ENGINEERING");
    ++replace.sequence;
    review.acknowledge(replace);
    REQUIRE(review.handoff().ready_for_plm_import);
}

TEST_CASE("PLM rejects stale, ambiguous or incomplete input before handoff", "[plm_bom]") {
    auto a = part("a", "R1");
    auto b = part("b", "R1");
    const Snapshot base("1", {a});
    REQUIRE_THROWS_AS(Review(base, Snapshot("2", {a}), base), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot("1", {a, b}), std::invalid_argument);
    b.variant = "other";
    REQUIRE(Snapshot("1", {a, b}).lines().size() == 2);
    b.line_id = "a";
    REQUIRE_THROWS_AS(Snapshot("1", {a, b}), std::invalid_argument);
    b.quantity = 2;
    REQUIRE_THROWS_AS(Snapshot("1", {b}), std::invalid_argument);
    b.refdes.push_back("R1");
    REQUIRE_THROWS_AS(Snapshot("1", {b}), std::invalid_argument);
    b.refdes.back() = "R2";
    b.aml = {""};
    REQUIRE_THROWS_AS(Snapshot("1", {b}), std::invalid_argument);
    b.aml = {"Alt-1"};
    b.mpn.clear();
    REQUIRE_THROWS_AS(Snapshot("1", {b}), std::invalid_argument);
    a.unit_cost_micros = std::numeric_limits<std::int64_t>::max();
    a.quantity = 2;
    a.refdes.push_back("R2");
    REQUIRE_THROWS_AS(Review(base, base, Snapshot("2", {a})).handoff(), std::overflow_error);
    auto json = base.json();
    json.replace(json.find("\"aml\""), 5, "\"unexpected\"");
    REQUIRE_THROWS_AS(Snapshot::from_json(json), std::invalid_argument);
    json = base.json();
    json.replace(json.find("\"quantity\":1"), 12, "\"quantity\":2");
    REQUIRE_THROWS_AS(Snapshot::from_json(json), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot::from_json(base.json() + "{}"), std::invalid_argument);
    const auto csv = base.csv();
    REQUIRE_THROWS_AS(Snapshot::from_csv(csv + "\"2\",bad"), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot::from_csv(csv + "\"1\",bad"), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot::from_csv(csv.substr(0, csv.find('\n'))), std::invalid_argument);
    auto invalid = csv;
    invalid.replace(invalid.find("\"125000\""), 8, "\"1.5\"");
    REQUIRE_THROWS_AS(Snapshot::from_csv(invalid), std::invalid_argument);
}

}  // namespace
