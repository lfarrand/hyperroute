// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "assembly_csv.hpp"
#include "kr/input_sha256.hpp"
#include "kr/parts_db_binding.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr::parts_db;
using kr::PartsDbBindingEngine;
using kr::input_sha256;

constexpr auto first = "2026-01-01T00:00:00Z";
constexpr auto second = "2026-02-01T00:00:00Z";
constexpr auto automatic = Policy::AUTO_SYNC_FROM_DB;
constexpr auto locked = Policy::LOCAL_OVERRIDE_LOCKED;

Fields original() {
    return {{Field::MPN, "X1"}, {Field::Manufacturer, "Example"}, {Field::Value, Quantity{"10", "kOhm"}},
            {Field::Tolerance, Quantity{"1", "%"}}, {Field::Rating, Quantity{"25", "V"}},
            {Field::Lifecycle, "ACTIVE"}, {Field::UnitCost, Quantity{"0.010", "USD"}},
            {Field::FootprintRef, "0402"}, {Field::SymbolRef, "resistor"},
            {Field::PinoutSha256, input_sha256("1,2")}, {Field::ComplianceFlags, List{"RoHS"}},
            {Field::ApprovedAlternates, List{}}, {Field::DatasheetSha256, input_sha256("sheet")},
            {Field::DatasheetUrl, "file:old"}, {Field::DNP, false}};
}

Instance bound(const std::string& key = "X1-0402") {
    Instance part{original(), Binding{"stock", key, "v1", {}}};
    for (const auto& [field, cell] : part.fields) part.binding->mappings[field] = {automatic};
    return part;
}

PartsDbBindingEngine engine(const Fields& updated) {
    return PartsDbBindingEngine(Snapshot("stock", "v2", second, {{"X1-0402", updated}}),
                                {Snapshot("stock", "v1", first, {{"X1-0402", original()}})});
}

kr::detail::JsonValue parse(const std::string& json) {
    kr::detail::JsonValue result;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(result, error));
    return result;
}

TEST_CASE("Parts catalog canonicalizes local tables and verifies their identities", "[parts_db_binding]") {
    Fields rich = original();
    rich[Field::Manufacturer] = "A\tB\nC, \"Q\"\\";
    rich[Field::ApprovedAlternates] = List{"A", "B"};
    rich[Field::DatasheetUrl] = {};
    std::vector<Row> rows{{"X1-0603", original()}, {"X1-0402", rich}};
    const Snapshot catalog("stock", "v1", first, rows);
    std::reverse(rows.begin(), rows.end());
    REQUIRE(Snapshot("stock", "v1", first, rows).json() == catalog.json());
    REQUIRE(Snapshot::from_json(catalog.json()).json() == catalog.json());
    REQUIRE(catalog.snapshot_sha256().size() == 64);
    REQUIRE(catalog.find("X1") == nullptr);
    REQUIRE(*catalog.find("X1-0402") == rich);
    auto tampered = catalog.json();
    tampered.replace(tampered.find("ACTIVE"), 6, "NRND");
    REQUIRE_THROWS_AS(Snapshot::from_json(tampered), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot("stock", "v1", first, rows, "bad"), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot("stock", "", first, rows), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot("stock", "v1", "yesterday", rows), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot("stock", "v1", "2026-02-29T00:00:00Z", rows), std::invalid_argument);
    REQUIRE_THROWS_AS(Snapshot("stock", "v1", "2026-01-01T00:00:00+", rows), std::invalid_argument);
    rows.push_back(rows.front());
    REQUIRE_THROWS_AS(Snapshot("stock", "v1", first, rows), std::invalid_argument);
}

TEST_CASE("Offline two-column input enforces the typed schema and exact primary key", "[parts_db_binding]") {
    const std::string header = "part_key,fields_json\n";
    const std::string row = "\"K,1\",\"{\"\"MPN\"\":\"\"A\"\",\"\"Value\"\":\"\"10k\"\"}\"\n";
    const Snapshot table("stock", "v1", first, {{"K,1", {{Field::MPN, "A"}, {Field::Value, "10k"}}}});
    REQUIRE(Snapshot::from_csv("stock", "v1", first, header + row, table.snapshot_sha256()).json() == table.json());
    for (const auto& bad : {"wrong\n", "part_key,fields_json\nK\n", "part_key,fields_json\nK,{\n",
                            "part_key,fields_json\nK,[]\n"}) {
        REQUIRE_THROWS_AS(Snapshot::from_csv("stock", "v1", first, bad), std::invalid_argument);
    }
    REQUIRE_THROWS_AS(Snapshot::from_csv("stock", "v1", first, header + row + row), std::invalid_argument);
    for (const auto& invalid : {R"({"UnitCost":1})", R"({"UnitCost":"12"})", R"({"PinoutSha256":"bad"})",
                                R"({"Value":{"decimal":"1..2","unit":"V"}})", R"({"ApprovedAlternates":[1]})",
                                R"({"PinNumber":"1"})", R"({"MPN":"A","MPN":"B"})"}) {
        REQUIRE_THROWS_AS(Snapshot("stock", "v1", first, {Row::from_columns("K", invalid)}),
                          std::invalid_argument);
    }
}

TEST_CASE("Audit uses full package keys and distinguishes missing, retired and unbound parts", "[parts_db_binding]") {
    auto other = original();
    other[Field::FootprintRef] = "0603";
    auto retired = original();
    retired[Field::Lifecycle] = "RETIRED";
    auto next = original();
    next[Field::Lifecycle] = "NRND";
    Snapshot old("stock", "v1", first, {{"X1-0402", original()}, {"X1-0603", other},
                                      {"deleted", original()}, {"retired", original()}});
    Snapshot target("stock", "v2", second, {{"X1-0402", next}, {"X1-0603", other}, {"retired", retired}});
    PartsDbBindingEngine db(target, {old});
    Design design{{"R1", bound()}, {"R2", bound("X1-0603")}, {"R3", bound("deleted")},
                  {"R4", bound("retired")}, {"R5", {}}, {"R6", bound()}, {"R7", bound("X1")}};
    design.at("R2").fields = other;
    design.at("R6").binding->db_id = "other";
    auto tx = db.preview(design);
    REQUIRE(tx.audit().at("R1").status == Status::SAFE_UPDATE_AVAILABLE);
    REQUIRE(tx.audit().at("R2").status == Status::CURRENT);
    for (const auto& id : {"R3", "R4", "R6", "R7"})
        REQUIRE(tx.audit().at(id).status == Status::MISSING_IN_DB);
    REQUIRE(tx.audit().at("R5").status == Status::UNBOUND);
    REQUIRE(tx.audit().at("R1").pinned_sha256 == old.snapshot_sha256());
    REQUIRE(parse(tx.json()).obj_val.at("snapshot_sha256").str_val == target.snapshot_sha256());
    auto expected = design;
    expected.at("R1").fields = next;
    expected.at("R1").binding->pinned_db_version = "v2";
    expected.at("R1").binding->pinned_sha256 = target.snapshot_sha256();
    tx.commit(design);
    REQUIRE(design_json(design) == design_json(expected));
    auto reissued = Snapshot("stock", "v2", second, {{"X1-0402", original()}});
    REQUIRE_THROWS_AS(PartsDbBindingEngine(reissued, {old}).preview(design), std::invalid_argument);
    REQUIRE_THROWS_AS(PartsDbBindingEngine(target, {old, old}), std::invalid_argument);
    REQUIRE_THROWS_AS(PartsDbBindingEngine(old, {target}), std::invalid_argument);
    REQUIRE_THROWS_AS(PartsDbBindingEngine(target, {Snapshot("stock", "v2", first, {})}), std::invalid_argument);
    REQUIRE_THROWS_AS(PartsDbBindingEngine(target).preview(design), std::invalid_argument);
    design.at("R1").binding->pinned_db_version.clear();
    REQUIRE_THROWS_AS(db.preview(design), std::invalid_argument);
}

TEST_CASE("Safe metadata refresh is atomic, hash guarded and exactly reversible", "[parts_db_binding]") {
    auto next = original();
    next[Field::UnitCost] = Quantity{"0.009", "USD"};
    next[Field::Lifecycle] = "NRND";
    next[Field::DatasheetUrl] = "file:new";
    next[Field::DatasheetSha256] = input_sha256("revision");
    next[Field::ApprovedAlternates] = List{"ALT2", "ALT1"};
    auto db = engine(next);
    Design design{{"sch/R1", bound()}, {"pcb/R1", bound()}};
    auto before = design_json(design);
    auto tx = db.preview(design);
    REQUIRE(design_json(design) == before);
    REQUIRE(tx.baseline_sha256() == input_sha256(before));
    REQUIRE(tx.baseline_sha256() != tx.result_sha256());
    REQUIRE(tx.audit().at("sch/R1").changes.size() == 5);
    REQUIRE_THROWS_AS(tx.rollback(design), std::logic_error);
    design.at("pcb/R1").binding->mappings[Field::DNP] = {locked};
    auto edited = design_json(design);
    REQUIRE_THROWS_AS(tx.commit(design), std::logic_error);
    REQUIRE(design_json(design) == edited);
    design.at("pcb/R1") = bound();
    auto& pre_commit = design.at("pcb/R1");
    tx.commit(design);
    pre_commit.fields[Field::DNP] = true;
    REQUIRE_THROWS_AS(tx.rollback(design), std::logic_error);
    pre_commit.fields[Field::DNP] = false;
    REQUIRE(input_sha256(design_json(design)) == tx.result_sha256());
    for (const auto& [id, part] : design) {
        REQUIRE(part.fields == next);
        REQUIRE(part.binding->pinned_db_version == "v2");
    }
    REQUIRE_THROWS_AS(tx.commit(design), std::logic_error);
    auto again = db.preview(design);
    REQUIRE(again.audit().at("pcb/R1").status == Status::CURRENT);
    REQUIRE(again.baseline_sha256() == again.result_sha256());
    again.commit(design);
    design.at("sch/R1").fields[Field::DNP] = true;
    REQUIRE_THROWS_AS(tx.rollback(design), std::logic_error);
    REQUIRE(std::get<bool>(design.at("sch/R1").fields.at(Field::DNP)));
    design.at("sch/R1").fields[Field::DNP] = false;
    tx.rollback(design);
    REQUIRE(design_json(design) == before);
    REQUIRE_THROWS_AS(tx.rollback(design), std::logic_error);
}

TEST_CASE("Breaking changes hold the entire instance, including metadata", "[parts_db_binding]") {
    const Fields changes{{Field::FootprintRef, "0603"}, {Field::SymbolRef, "renumbered"},
                         {Field::PinoutSha256, input_sha256("2,1")}, {Field::Rating, Quantity{"25", "mV"}},
                         {Field::Value, Quantity{"100", "kOhm"}}, {Field::Tolerance, Quantity{"5", "%"}}};
    for (const auto& [field, value] : changes) {
        CAPTURE(static_cast<int>(field));
        auto next = original();
        next[field] = value;
        next[Field::Lifecycle] = "NRND";
        auto db = engine(next);
        Design design{{"R", bound()}};
        if (field == Field::PinoutSha256) design.at("R").binding->mappings.erase(field);
        auto tx = db.preview(design);
        REQUIRE(tx.audit().at("R").status == Status::BREAKING_CHANGE_HOLD);
        REQUIRE(tx.audit().at("R").changes.size() == 2);
        REQUIRE(tx.baseline_sha256() == tx.result_sha256());
        REQUIRE_THROWS_AS(db.preview(design, Selection{{"R", {field}}}), std::invalid_argument);
        REQUIRE_THROWS_AS(db.preview(design, Selection{{"R", {Field::Lifecycle}}}), std::invalid_argument);
    }
    auto next = original();
    next.erase(Field::PinoutSha256);
    auto tx = engine(next).preview({{"R", bound()}});
    REQUIRE(tx.audit().at("R").status == Status::BREAKING_CHANGE_HOLD);
    REQUIRE_FALSE(tx.audit().at("R").changes.front().incoming);
}

TEST_CASE("A held record cannot enter a mixed selection or block an independent safe record", "[parts_db_binding]") {
    auto changed = original();
    changed[Field::UnitCost] = Quantity{"0.03", "USD"};
    auto broken = changed;
    broken[Field::Rating] = Quantity{"50", "V"};
    Snapshot v1("stock", "v1", first, {{"A", original()}, {"B", original()}});
    Snapshot v2("stock", "v2", second, {{"A", changed}, {"B", broken}});
    PartsDbBindingEngine db(v2, {v1});
    Design design{{"R1", bound("A")}, {"R2", bound("B")}};
    design.at("R2").binding->mappings = {{Field::UnitCost, {automatic}}};
    const auto bytes = design_json(design);
    const Selection both{{"R1", {Field::UnitCost}}, {"R2", {Field::UnitCost}}};
    REQUIRE_THROWS_AS(db.preview(design, both), std::invalid_argument);
    REQUIRE(design_json(design) == bytes);
    auto tx = db.preview(design);
    REQUIRE(tx.audit().at("R2").status == Status::BREAKING_CHANGE_HOLD);
    tx.commit(design);
    REQUIRE(design.at("R1").fields == changed);
    REQUIRE(design.at("R2").fields == original());
    REQUIRE(design.at("R2").binding->pinned_db_version == "v1");
    tx.rollback(design);
    REQUIRE(design_json(design) == bytes);
}

TEST_CASE("Overrides, unmapped fields and undeclared local edits survive auto sync", "[parts_db_binding]") {
    auto next = original();
    next[Field::UnitCost] = Quantity{"0.001", "USD"};
    next[Field::Manufacturer] = "different";
    next[Field::Lifecycle] = "NRND";
    next[Field::MPN] = "X1-new";
    Design design{{"R", bound()}};
    auto& part = design.at("R");
    part.binding->mappings.erase(Field::MPN);
    part.binding->mappings[Field::Manufacturer] = {Policy::IGNORE};
    part.binding->mappings[Field::Value] = {locked};
    part.binding->mappings[Field::DNP] = {locked};
    part.fields[Field::Value] = "tuned";
    part.fields[Field::DNP] = true;
    part.fields[Field::Lifecycle] = "local";
    auto expected = design;
    expected.at("R").fields[Field::UnitCost] = next.at(Field::UnitCost);
    auto db = engine(next);
    auto tx = db.preview(design);
    REQUIRE(tx.audit().at("R").status == Status::LOCAL_OVERRIDE_CONFLICT);
    REQUIRE(tx.audit().at("R").changes.size() == 4);
    REQUIRE_FALSE(tx.audit().at("R").advance_pin);
    REQUIRE_THROWS_AS(db.preview(design, Selection{{"R", {Field::Value, Field::UnitCost}}}), std::invalid_argument);
    tx.commit(design);
    REQUIRE(design_json(design) == design_json(expected));
    REQUIRE(db.preview(design).result_sha256() == tx.result_sha256());
}

TEST_CASE("A partial selection preserves the old pin until prompts are explicitly approved", "[parts_db_binding]") {
    auto next = original();
    next[Field::Manufacturer] = "revised";
    next[Field::Lifecycle] = "NRND";
    auto db = engine(next);
    Design design{{"A", bound()}, {"B", bound()}};
    design.at("A").binding->mappings[Field::Manufacturer] = {Policy::PROMPT_ON_CHANGE};
    auto part = db.preview(design, Selection{{"A", {Field::Lifecycle}}});
    REQUIRE_FALSE(part.audit().at("A").advance_pin);
    REQUIRE_FALSE(part.audit().at("B").advance_pin);
    part.commit(design);
    REQUIRE(design.at("A").fields.at(Field::Lifecycle) == next.at(Field::Lifecycle));
    REQUIRE(design.at("A").fields.at(Field::Manufacturer) == original().at(Field::Manufacturer));
    REQUIRE(design.at("B").fields == original());
    auto defaults = db.preview(design);
    REQUIRE_FALSE(defaults.audit().at("A").changes.front().selected);
    REQUIRE(defaults.audit().at("B").advance_pin);
    auto explicit_tx = db.preview(design, Selection{{"A", {Field::Manufacturer}}});
    REQUIRE(explicit_tx.audit().at("A").advance_pin);
    explicit_tx.commit(design);
    REQUIRE(design.at("A").fields == next);
    REQUIRE(design.at("A").binding->pinned_db_version == "v2");
    REQUIRE(design.at("B").binding->pinned_db_version == "v1");
    REQUIRE_THROWS_AS(db.preview(design, Selection{{"missing", {Field::MPN}}}), std::invalid_argument);
    REQUIRE_THROWS_AS(db.preview(design, Selection{{"A", {Field::Manufacturer}}}), std::invalid_argument);
}

TEST_CASE("Explicit null may keep, clear or reject while absent columns are left alone", "[parts_db_binding]") {
    auto next = original();
    next.erase(Field::Manufacturer);
    next[Field::DatasheetUrl] = {};
    auto db = engine(next);
    Design design{{"R", bound()}};
    auto keep = db.preview(design);
    REQUIRE(keep.result_sha256() == keep.baseline_sha256());
    REQUIRE(keep.audit().at("R").changes.front().action == Action::KEEP_NULL);
    design.at("R").binding->mappings[Field::DatasheetUrl] = {automatic, NullPolicy::REJECT};
    REQUIRE_THROWS_AS(db.preview(design), std::invalid_argument);
    design.at("R").binding->mappings[Field::DatasheetUrl] = {automatic, NullPolicy::CLEAR};
    auto clear = db.preview(design);
    clear.commit(design);
    REQUIRE_FALSE(design.at("R").fields.contains(Field::DatasheetUrl));
    REQUIRE(design.at("R").fields.contains(Field::Manufacturer));
    REQUIRE(db.preview(design).audit().at("R").changes.empty());
}

TEST_CASE("Sparse catalog views only own columns they publish", "[parts_db_binding]") {
    auto old = Row::from_columns("X1-0402", R"({"Lifecycle":"ACTIVE"})");
    auto next = Row::from_columns("X1-0402", R"({"Lifecycle":"NRND","DatasheetUrl":null})");
    PartsDbBindingEngine db(Snapshot("stock", "v2", second, {next}), {Snapshot("stock", "v1", first, {old})});
    Design design{{"R", bound()}};
    design.at("R").fields[Field::DatasheetUrl] = {};
    design.at("R").binding->mappings[Field::DatasheetUrl] = {automatic, NullPolicy::REJECT};
    REQUIRE_THROWS_AS(db.preview(design), std::invalid_argument);
    design.at("R").binding->mappings[Field::DatasheetUrl] = {automatic, NullPolicy::KEEP_LOCAL};
    auto tx = db.preview(design);
    REQUIRE(tx.audit().at("R").status == Status::SAFE_UPDATE_AVAILABLE);
    REQUIRE(tx.audit().at("R").changes.size() == 1);
    tx.commit(design);
    REQUIRE(design.at("R").fields.at(Field::Lifecycle) == next.fields.at(Field::Lifecycle));
    REQUIRE(design.at("R").fields.at(Field::PinoutSha256) == original().at(Field::PinoutSha256));
}

TEST_CASE("Reports preserve exact typed values, escaping, stable order and no-change rows", "[parts_db_binding]") {
    auto next = original();
    next[Field::Manufacturer] = "A,\"B\"\nC";
    next[Field::UnitCost] = Quantity{"2.00", "USD"};
    auto db = engine(next);
    const std::string id = "A,\"B\"\n1";
    Design design{{"Z", {}}, {id, bound()}};
    design.at(id).fields.erase(Field::Manufacturer);
    auto tx = db.preview(design);
    Design reversed{{id, design.at(id)}, {"Z", {}}};
    REQUIRE(tx.json() == db.preview(reversed).json());
    REQUIRE(tx.csv() == db.preview(reversed).csv());
    const auto report = parse(tx.json());
    const auto& instances = report.obj_val.at("instances").arr_val;
    REQUIRE(instances.size() == 2);
    REQUIRE(instances.front().obj_val.at("instance_id").str_val == id);
    const auto& changes = instances.front().obj_val.at("changes").arr_val;
    REQUIRE_FALSE(changes.front().obj_val.contains("local"));
    REQUIRE(changes.front().obj_val.at("incoming").str_val == "A,\"B\"\nC");
    REQUIRE(changes.back().obj_val.at("pinned").obj_val.at("decimal").str_val == "0.010");
    REQUIRE(changes.back().obj_val.at("incoming").obj_val.at("decimal").str_val == "2.00");
    const auto rows = kr::detail::read_csv(tx.csv(), "audit");
    REQUIRE(rows.size() == 4);
    for (const auto& row : rows) REQUIRE(row.size() == 19);
    REQUIRE(rows[1][5] == id);
    REQUIRE(rows[1][17].empty());
    REQUIRE(parse(rows[1][18]).str_val == "A,\"B\"\nC");
    REQUIRE(rows[2][0] == tx.baseline_sha256());
    REQUIRE(rows[2][1] == tx.result_sha256());
    REQUIRE(rows[3][10] == "UNBOUND");
}
}  // namespace
