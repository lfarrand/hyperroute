// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/assembly_stock.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace {

using namespace kr;
using namespace std::chrono;

const AssemblyPinMap pins{{"1", "IN"}, {"2", "OUT"}};
const VariantCostPart original{"Maker", "P1", "S2"};
const VariantCostPart alternate{"Other", "P2", "S2"};

AssemblyPart fitted(std::string ref) {
    AssemblyPart part;
    part.reference = std::move(ref);
    part.manufacturer = original.manufacturer;
    part.mpn = original.order_code;
    part.package = original.package;
    return part;
}

AssemblyBatch batch(std::string variant) {
    AssemblyBatch b;
    b.board = "Control";
    b.assembly.variant = std::move(variant);
    b.boards = 6;
    b.assembly.parts.push_back(fitted("U1"));
    b.by_reference["U1"].pins = pins;
    return b;
}

AssemblyStockOffer supply(VariantCostPart part, std::string id, std::int64_t stock) {
    VariantCostOffer offer;
    offer.channel = "Local";
    offer.offer_id = std::move(id);
    offer.part = std::move(part);
    offer.public_stock = true;
    offer.stock_date = 2026y/December/20;
    offer.stock = stock;
    return {offer, pins};
}

AssemblyOrder order() {
    return {2026y/December/20, 2026y/December/29,
            {batch("A"), batch("B")}, {supply(original, "Main", 10)}};
}

void check_balance(const AssemblyStockReport& report) {
    std::vector<std::int64_t> totals(report.purchases.size());
    for (const auto& row : report.demand) {
        auto remaining = row.required;
        for (const auto& [index, units] : row.assigned) {
            REQUIRE(index < totals.size());
            REQUIRE(units > 0);
            REQUIRE(units <= remaining);
            remaining -= units;
            totals[index] += units;
        }
        REQUIRE(remaining == row.shortage);
    }
    for (std::size_t i = 0; i < totals.size(); ++i) {
        const auto& purchase = report.purchases[i];
        REQUIRE(totals[i] == purchase.allocated);
        REQUIRE(purchase.allocated <= purchase.ordered);
        REQUIRE(purchase.ordered <= purchase.stock);
    }
}

TEST_CASE("Two variants share ten units and lack two", "[assembly-stock]") {
    auto input = order();
    const auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Shortage);
    REQUIRE(report.demand.size() == 2);
    REQUIRE(report.demand[0].shortage == 0);
    REQUIRE(report.demand[1].shortage == 2);
    REQUIRE(report.purchases.size() == 1);
    REQUIRE(report.purchases[0].ordered == 10);
    check_balance(report);
    std::reverse(input.batches.begin(), input.batches.end());
    REQUIRE(format_assembly_stock_json(allocate_assembly_stock(input)) == format_assembly_stock_json(report));
}

TEST_CASE("A later reference moves earlier units to its approved alternate", "[assembly-stock]") {
    auto input = order();
    input.offers.push_back(supply(alternate, "Alt", 2));
    REQUIRE(allocate_assembly_stock(input).status == AssemblyStockStatus::Shortage);
    input.batches[0].by_reference.at("U1").alternates.insert(alternate);
    const auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Complete);
    REQUIRE(report.purchases.size() == 2);
    REQUIRE(report.purchases[0].part == alternate);
    REQUIRE(report.demand.at(0).assigned.at(0) == 2);
    REQUIRE(report.demand.at(0).assigned.at(1) == 4);
    REQUIRE(report.demand.at(1).assigned.size() == 1);
    REQUIRE(report.demand.at(1).assigned.at(1) == 6);
    check_balance(report);
    std::reverse(input.offers.begin(), input.offers.end());
    std::reverse(input.batches.begin(), input.batches.end());
    REQUIRE(format_assembly_stock_json(allocate_assembly_stock(input)) == format_assembly_stock_json(report));
}

TEST_CASE("The board and reference restrict approvals even when the variant matches", "[assembly-stock]") {
    auto input = order();
    input.batches[1] = batch("A");
    input.batches[1].board = "Power";
    auto& a = input.batches[0];
    a.assembly.parts[0].exclude_from_bom = true;
    a.assembly.parts.push_back(fitted("U2"));
    a.assembly.parts.push_back(fitted("U3"));
    a.assembly.parts.back().dnp = true;
    a.by_reference["U2"] = {pins, {alternate}};
    input.offers.push_back(supply(alternate, "Alt", 100));
    const auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Shortage);
    REQUIRE(report.demand.size() == 3);
    REQUIRE(report.demand[1].reference == "U2");
    REQUIRE(report.demand[1].assigned.at(0) == 6);
    REQUIRE(report.demand[2].board == "Power");
    REQUIRE(report.demand[2].shortage == 2);
    check_balance(report);
    std::reverse(a.assembly.parts.begin(), a.assembly.parts.end());
    REQUIRE(format_assembly_stock_json(allocate_assembly_stock(input)) == format_assembly_stock_json(report));
}

TEST_CASE("Stock uses full packs and one minimum across all batches", "[assembly-stock]") {
    auto input = order();
    auto& offer = input.offers.front().offer;
    offer.pack_size = 5;
    offer.minimum_order = 11;
    offer.stock = 14;
    const auto blocked = allocate_assembly_stock(input);
    REQUIRE(blocked.status == AssemblyStockStatus::Shortage);
    REQUIRE(blocked.purchases.empty());
    offer.stock = 15;
    auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Complete);
    REQUIRE(report.purchases.at(0).allocated == 12);
    REQUIRE(report.purchases.at(0).ordered == 15);
    check_balance(report);
    offer.minimum_order = 17;
    offer.stock = 20;
    report = allocate_assembly_stock(input);
    REQUIRE(report.purchases.at(0).ordered == 20);
    check_balance(report);
    offer.stock = offer.pack_size = std::numeric_limits<std::int64_t>::max();
    report = allocate_assembly_stock(input);
    REQUIRE(report.purchases.at(0).ordered == offer.stock);
    check_balance(report);
}

TEST_CASE("The fitted part and stable channel and offer keys break ties", "[assembly-stock]") {
    auto input = order();
    input.offers = {supply(original, "Z", 20), supply(original, "A", 20),
                    supply(alternate, "0", 20), supply(original, "A", 20)};
    input.offers.back().offer.channel = "Second";
    input.offers[1].offer.stock_date = input.as_of;
    for (auto& b : input.batches) b.by_reference.at("U1").alternates.insert(alternate);
    const auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Complete);
    REQUIRE(report.purchases.size() == 1);
    REQUIRE(report.purchases[0].channel == "Local");
    REQUIRE(report.purchases[0].offer_id == "A");
    std::reverse(input.offers.begin(), input.offers.end());
    REQUIRE(format_assembly_stock_json(allocate_assembly_stock(input)) == format_assembly_stock_json(report));
}

TEST_CASE("An approval cannot override the pin map, part identity or quote window", "[assembly-stock]") {
    auto input = order();
    input.batches[1].by_reference.at("U1").alternates.insert(alternate);
    auto& entry = input.offers.emplace_back(supply(alternate, "Alt", 20));
    SECTION("Swapped pins") { entry.pins = {{"1", "OUT"}, {"2", "IN"}}; }
    SECTION("Extra pin") { entry.pins["3"] = "NC"; }
    SECTION("Package") { entry.offer.part.package = "S3"; }
    SECTION("Manufacturer") { entry.offer.part.manufacturer = "Unknown"; }
    SECTION("Code") { entry.offer.part.order_code = "P3"; }
    SECTION("Private") { entry.offer.public_stock = false; }
    SECTION("Stale") { entry.offer.stock_date = 2026y/December/19; }
    SECTION("Future") { entry.offer.stock_date = 2026y/December/30; }
    const auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Shortage);
    REQUIRE(report.demand.at(1).shortage == 2);
    REQUIRE(report.purchases.size() == 1);
    REQUIRE(report.purchases[0].part == original);
}

TEST_CASE("Invalid order evidence gives no allocation", "[assembly-stock]") {
    auto input = order();
    auto& first = input.batches.front();
    auto& entry = input.offers.front();
    SECTION("Duplicate offer with another part") { input.offers.push_back(supply(alternate, "Main", 10)); }
    SECTION("Duplicate reference") { first.assembly.parts.push_back(fitted("U1")); }
    SECTION("Duplicate batch") { input.batches.back() = first; }
    SECTION("Missing batch") { input.batches.clear(); }
    SECTION("No board") { first.board.clear(); }
    SECTION("No boards") { first.boards = 0; }
    SECTION("No part") { first.assembly.parts[0].mpn = "~"; }
    SECTION("No reference approval") { first.by_reference.clear(); }
    SECTION("No signal") { first.by_reference.at("U1").pins["1"].clear(); }
    SECTION("Wrong package approval") { first.by_reference.at("U1").alternates.insert({"M", "P", "S3"}); }
    SECTION("Invalid range") { std::swap(input.oldest_quote, input.as_of); }
    SECTION("No date") { entry.offer.stock_date = {}; }
    SECTION("No channel") { entry.offer.channel.clear(); }
    SECTION("No ID") { entry.offer.offer_id = " "; }
    SECTION("No offer pin map") { entry.pins.clear(); }
    SECTION("No pack") { entry.offer.pack_size = 0; }
    SECTION("No minimum") { entry.offer.minimum_order = 0; }
    SECTION("Negative stock") { entry.offer.stock = -1; }
    const auto report = allocate_assembly_stock(input);
    REQUIRE(report.status == AssemblyStockStatus::Invalid);
    REQUIRE_FALSE(report.reason.empty());
    REQUIRE(report.purchases.empty());
    REQUIRE(report.demand.empty());
}

TEST_CASE("All three by three approval patterns match exhaustive assignment", "[assembly-stock]") {
    auto input = order();
    input.batches.push_back(batch("C"));
    input.offers.clear();
    for (const auto* id : {"X", "Y", "Z"})
        input.offers.push_back(supply({"Maker", id, "S2"}, id, 1));

    for (unsigned mask = 0; mask < 512; ++mask) {
        CAPTURE(mask);
        for (unsigned i = 0; i < 3; ++i) {
            auto& b = input.batches[i];
            b.boards = 1;
            auto& approved = b.by_reference.at("U1").alternates;
            approved.clear();
            for (unsigned j = 0; j < 3; ++j)
                if (mask & (1u << (3 * i + j))) approved.insert(input.offers[j].offer.part);
        }
        // Any partial matching extends to a permutation if we ignore its unused pairs.
        unsigned best = 0;
        unsigned perm[] = {0, 1, 2};
        do {
            unsigned count = 0;
            for (unsigned i = 0; i < 3; ++i)
                count += (mask >> (3 * i + perm[i])) & 1u;
            best = std::max(best, count);
        } while (std::next_permutation(perm, perm + 3));

        const auto report = allocate_assembly_stock(input);
        REQUIRE(report.demand.size() == 3);
        REQUIRE(report.purchases.size() == best);
        REQUIRE(report.status == (best == 3 ? AssemblyStockStatus::Complete : AssemblyStockStatus::Shortage));
        check_balance(report);
        for (std::size_t i = 0; i < 3; ++i) {
            const auto& assigned = report.demand[i].assigned;
            if (assigned.empty()) continue;
            const auto& part = report.purchases.at(assigned.begin()->first).part;
            REQUIRE(input.batches[i].by_reference.at("U1").alternates.contains(part));
        }
    }
}

TEST_CASE("Search exhaustion discards partial results", "[assembly-stock]") {
    auto input = order();
    for (std::size_t limit : {0u, 4u}) {
        input.search_limit = limit;
        const auto report = allocate_assembly_stock(input);
        REQUIRE(report.status == AssemblyStockStatus::Unknown);
        REQUIRE(report.purchases.empty());
        REQUIRE(report.demand.empty());
        REQUIRE(format_assembly_stock_json(report).find("\"unknown\"") != std::string::npos);
    }
}

TEST_CASE("Stock JSON round trips escaped labels and exact purchase quantities", "[assembly-stock]") {
    auto input = order();
    input.batches[0].board = "A\"B\\C";
    auto& offer = input.offers.front().offer;
    offer.stock = offer.minimum_order = 9'007'199'254'740'993LL;
    const auto report = allocate_assembly_stock(input);
    const auto json = format_assembly_stock_json(report);
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(parsed, error));
    const auto& root = parsed.obj_val;
    REQUIRE(root.at("status").str_val == "complete");
    const auto& row = root.at("demand").arr_val.at(0).obj_val;
    REQUIRE(row.at("board").str_val == input.batches[0].board);
    REQUIRE(row.at("fitted").obj_val.at("mpn").str_val == original.order_code);
    const auto& link = row.at("assigned").arr_val.at(0).obj_val;
    REQUIRE(link.at("units").int_val == 6);
    const auto index = static_cast<std::size_t>(link.at("purchase").int_val);
    const auto& purchase = root.at("purchases").arr_val.at(index).obj_val;
    REQUIRE(purchase.at("offer_id").str_val == offer.offer_id);
    REQUIRE(purchase.at("allocated").int_val == 12);
    REQUIRE(purchase.at("ordered").int_val == offer.stock);
    REQUIRE(purchase.at("stock_date").arr_val.at(2).int_val == 20);
}

}  // namespace
