// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/variant_cost.hpp"

#include <limits>

namespace {

using namespace std::chrono;
constexpr auto quote_start = 2026y/December/1;
constexpr auto quote_end = 2026y/December/28;
constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
const kr::VariantCostRequest request{5, "JLCPCB assembly", "USD", quote_start, quote_end};
const kr::VariantCostOffer resistor{
    {"A", "R", "Lib:R"}, request.channel, "C1", "USD", true, quote_start,
    100, 1, 1, {{10, 12345}, {1, 20001}, {11, 12000}}};

kr::AssemblyVariantReport one_part() {
    kr::AssemblyVariantReport assembly;
    auto& part = assembly.parts.emplace_back();
    part.reference = "R1";
    part.manufacturer = "A";
    part.mpn = "R";
    part.package = "Lib:R";
    return assembly;
}

void refused(const kr::VariantCostOffer& offer, const std::string& reason) {
    const auto result = kr::calculate_variant_cost(one_part(), request, {offer});
    REQUIRE_FALSE(result.total_micros);
    REQUIRE(result.lines.size() == 1);
    CHECK_FALSE(result.lines[0].subtotal_micros);
    CHECK(result.lines[0].refusal == reason);
}

}  // namespace

TEST_CASE("Two assembly variants use the exact fitted parts and local offers", "[variant-cost]") {
    const auto pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20260101) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (variants (variant (name "A")) (variant (name "B")))
      (footprint "Lib:R" (layer "F.Cu") (at 1 1) (uuid "a") (path "/a")
        (property "Reference" "R1") (property "Value" "1k")
        (property "Manufacturer" "A") (property "MPN" "R"))
      (footprint "Lib:R" (layer "F.Cu") (at 2 1) (uuid "b") (path "/b")
        (property "Reference" "R2") (property "Value" "1k")
        (property "Manufacturer" "A") (property "MPN" "R")
        (variant (name "B") (field (name "Manufacturer") (value "B"))
          (field (name "MPN") (value "ALT")) (field (name "Footprint") (value "Lib:S"))))
      (footprint "Lib:J" (layer "F.Cu") (at 3 1) (uuid "c") (path "/c")
        (property "Reference" "J1") (property "Value" "Jack")
        (property "Manufacturer" "Z") (property "MPN" "J") (attr exclude_from_pos_files))
      (footprint "Lib:R" (layer "F.Cu") (at 4 1) (uuid "d") (path "/d")
        (property "Reference" "R3") (property "Value" "1k")
        (property "Manufacturer" "A") (property "MPN" "R") (attr dnp))
    ))");
    const std::vector<kr::VariantCostOffer> offers{
        resistor,
        {{"B", "ALT", "Lib:S"}, request.channel, "C2", "USD", true, quote_end, 5, 1, 1, {{1, 31000}}},
        {{"Z", "J", "Lib:J"}, request.channel, "C3", "USD", true, quote_end, 8, 7, 4, {{8, 250001}}}};
    kr::AssemblyVariantOptions options;
    options.project_json = "{}";
    options.variant = "A";
    const auto a = kr::calculate_variant_cost(kr::audit_assembly_variant(pcb, options), request, offers);
    CHECK(a.variant == "A");
    REQUIRE(a.lines.size() == 2);
    CHECK(a.lines[0].references == std::vector<std::string>{"R1", "R2"});
    CHECK(a.lines[0].offer_id == "C1");
    CHECK(a.lines[0].currency == "USD");
    CHECK(a.lines[0].stock_date == quote_start);
    CHECK(a.lines[0].required == 10);
    CHECK(a.lines[0].subtotal_micros == 123450);
    CHECK(a.lines[1].offer_id == "C3");
    CHECK(a.lines[1].required == 5);
    CHECK(a.lines[1].ordered == 8);
    CHECK(a.lines[1].excess == 3);
    CHECK(a.lines[1].subtotal_micros == 2000008);
    CHECK(a.total_micros == 2123458);

    options.variant = "B";
    const auto b = kr::calculate_variant_cost(kr::audit_assembly_variant(pcb, options), request, offers);
    REQUIRE(b.lines.size() == 3);
    CHECK(b.lines[0].subtotal_micros == 100005);
    CHECK(b.lines[1].offer_id == "C2");
    CHECK(b.lines[1].subtotal_micros == 155000);
    CHECK(b.total_micros == 2255013);
}

TEST_CASE("The order quantity selects the inclusive price break", "[variant-cost]") {
    auto order = request;
    for (auto [count, price] : {std::pair{9, 20001}, {10, 12345}, {11, 12000}}) {
        order.boards = count;
        const auto report = kr::calculate_variant_cost(one_part(), order, {resistor});
        REQUIRE(report.total_micros == count * price);
        REQUIRE(report.lines.front().price_break);
        CHECK(report.lines.front().price_break->unit_price_micros == price);
    }
    auto offer = resistor;
    offer.minimum_order = 9;
    offer.pack_size = 5;
    offer.stock = 9;
    refused(offer, "Insufficient public stock");
    offer.stock = 10;
    CHECK(kr::calculate_variant_cost(one_part(), request, {offer}).total_micros == 123450);
}

TEST_CASE("An independent supplier can quote an exact amount above 2^53", "[variant-cost]") {
    auto order = request;
    auto offer = resistor;
    order.channel = offer.channel = "Local supplier";
    order.boards = offer.stock = 9007199254740993LL;
    offer.breaks = {{1, 10}, {9007199254740993LL, 3}, {9007199254740994LL, 2}};
    const auto report = kr::calculate_variant_cost(one_part(), order, {offer});
    REQUIRE(report.total_micros == 27021597764222979LL);
    CHECK(report.lines.front().ordered == order.boards);
    CHECK(report.lines.front().excess == 0);
}

TEST_CASE("Private stock and other sales channels cannot supply the order", "[variant-cost]") {
    auto private_offer = resistor;
    private_offer.public_stock = false;
    auto lcsc = resistor;
    lcsc.channel = "LCSC component supply";
    lcsc.breaks = {{1, 100}};
    const std::vector<kr::VariantCostOffer> offers{lcsc, private_offer, resistor};
    CHECK(kr::calculate_variant_cost(one_part(), request, offers).total_micros == 100005);
    auto order = request;
    order.channel = lcsc.channel;
    CHECK(kr::calculate_variant_cost(one_part(), order, offers).total_micros == 500);
    CHECK_FALSE(kr::calculate_variant_cost(one_part(), request, {lcsc, private_offer}).total_micros);
    auto offer = resistor;
    SECTION("Manufacturer") { offer.part.manufacturer = "a"; }
    SECTION("Order code") { offer.part.order_code = "R-1"; }
    SECTION("Package") { offer.part.package = "Lib:S"; }
    refused(offer, "No public offer for this part and channel");
}

TEST_CASE("A duplicate stock record or mixed currencies leave the total empty", "[variant-cost]") {
    auto assembly = one_part();
    auto other = resistor;
    SECTION("Two records for the same part") {
        other.offer_id = "C2";
        const auto report = kr::calculate_variant_cost(assembly, request, {resistor, other});
        REQUIRE_FALSE(report.total_micros);
        CHECK(report.lines.front().refusal == "More than one public offer for this part and channel");
        return;
    }
    auto part = assembly.parts.front();
    part.reference = "R2";
    part.package = other.part.package = "Lib:S";
    assembly.parts.push_back(part);
    SECTION("One stock record for two packages") {
        const auto report = kr::calculate_variant_cost(assembly, request, {resistor, other});
        REQUIRE_FALSE(report.total_micros);
        REQUIRE(report.lines.size() == 2);
        for (const auto& line : report.lines) CHECK(line.refusal == "Duplicate offer ID");
    }
    SECTION("A second currency") {
        other.offer_id = "C2";
        other.currency = "EUR";
        const auto report = kr::calculate_variant_cost(assembly, request, {resistor, other});
        REQUIRE_FALSE(report.total_micros);
        REQUIRE(report.lines.size() == 2);
        CHECK(report.lines[0].subtotal_micros == 100005);
        CHECK_FALSE(report.lines[1].subtotal_micros);
        CHECK(report.lines[1].refusal == "Offer currency differs from the requested currency");
    }
    SECTION("Sum overflow") {
        other.offer_id = "C2";
        other.breaks = {{1, maximum / 5}};
        const auto report = kr::calculate_variant_cost(assembly, request, {resistor, other});
        CHECK_FALSE(report.total_micros);
        CHECK(report.refusal == "Total overflow");
    }
}

TEST_CASE("Incomplete or invalid offers give specific refusals", "[variant-cost]") {
    auto offer = resistor;
    SECTION("Missing ID") { offer.offer_id.clear(); refused(offer, "Missing offer ID"); }
    SECTION("Missing currency") { offer.currency.clear(); refused(offer, "Missing or invalid offer currency"); }
    SECTION("No date") { offer.stock_date = {}; refused(offer, "Missing or invalid stock date"); }
    SECTION("Stale") { offer.stock_date = 2026y/November/30; refused(offer, "Stale quote"); }
    SECTION("Future") { offer.stock_date = 2026y/December/29; refused(offer, "Future quote"); }
    SECTION("Invalid pack") { offer.pack_size = 0; refused(offer, "Invalid minimum order or pack size"); }
    SECTION("No tier") { offer.breaks = {{6, 1}}; refused(offer, "No applicable price break"); }
    SECTION("No price at this tier") {
        offer.breaks = {{1, 42}, {5, std::nullopt}};
        refused(offer, "Missing unit price");
    }
    SECTION("Duplicate tier") {
        offer.breaks = {{5, 21}, {5, 22}};
        refused(offer, "Invalid or duplicate price break");
    }
    SECTION("Negative price") { offer.breaks = {{1, -1}}; refused(offer, "Negative unit price"); }
    SECTION("Order overflow") {
        offer.minimum_order = maximum;
        offer.pack_size = 2;
        refused(offer, "Order quantity overflow");
    }
    SECTION("Subtotal overflow") { offer.breaks = {{1, maximum}}; refused(offer, "Subtotal overflow"); }
}

TEST_CASE("The calculation checks the request and the part identity", "[variant-cost]") {
    auto order = request;
    auto assembly = one_part();
    SECTION("Missing manufacturer") { assembly.parts.front().manufacturer.clear(); }
    SECTION("No board") { order.boards = 0; }
    SECTION("No channel") { order.channel = " "; }
    SECTION("No currency") { order.currency.clear(); }
    SECTION("Invalid dates") { order.oldest_quote = 2027y/January/1; }
    SECTION("Required quantity overflow") {
        auto second = assembly.parts.front();
        second.reference = "R2";
        assembly.parts.push_back(second);
        order.boards = maximum;
    }
    const auto report = kr::calculate_variant_cost(assembly, order, {resistor});
    CHECK_FALSE(report.total_micros);
    CHECK_FALSE(report.refusal.empty());
}

TEST_CASE("A dated catalog charges each feeder once and each fitted side once", "[variant-cost][panel]") {
    auto assembly = one_part();
    assembly.parts.front().layer = "F.Cu";
    auto back = assembly.parts.front();
    back.reference = "R2";
    back.layer = "B.Cu";
    assembly.parts.push_back(back);
    auto diode = back;
    diode.mpn = "D";
    diode.reference = "D1";
    assembly.parts.push_back(diode);
    auto basic = resistor;
    basic.part.order_code = "D";
    basic.offer_id = "C2";
    basic.minimum_order = 9;
    basic.pack_size = 4;
    kr::AssemblyCatalog catalog{quote_start, request.channel, request.currency,
        {{resistor, kr::FeederTier::Extended, kr::SupplyForm::CutTape},
         {basic, kr::FeederTier::Basic, kr::SupplyForm::Reel}}, 3, 1, 2500000, 400000, 300000};
    const auto estimate = [&] { return kr::calculate_assembly_cost(assembly, request, catalog); };
    const auto result = estimate();
    CHECK(result.snapshot_date == quote_start);
    CHECK(result.snapshot_status == kr::SnapshotStatus::Current);
    REQUIRE(result.lines.size() == 2);
    CHECK(result.lines[0].required == 5);
    CHECK(result.lines[0].attrition == 1);
    CHECK(result.lines[0].ordered == 12);
    CHECK(result.lines[0].feeder_micros == 0);
    CHECK(result.lines[1].required == 10);
    CHECK(result.lines[1].ordered == 13);
    CHECK(result.lines[1].feeder_micros == 2500000);
    CHECK(result.total_micros == 3500000);  // 25 x 12000 + 2500000 + 400000 + 300000.
    std::swap(catalog.parts[0], catalog.parts[1]);
    CHECK(estimate().total_micros == result.total_micros);
    assembly.parts[1].dnp = assembly.parts[2].dnp = true;
    CHECK(estimate().total_micros == 3060008);  // 8 x 20001 plus one feeder and top setup.
    assembly.parts.front().dnp = true;
    CHECK(estimate().total_micros == 0);
}

TEST_CASE("Incomplete or stale offline estimates omit the total", "[variant-cost]") {
    auto assembly = one_part();
    assembly.parts.front().layer = "F.Cu";
    kr::AssemblyCatalog catalog{quote_start, request.channel, request.currency,
        {{resistor, kr::FeederTier::Extended, kr::SupplyForm::CutTape}}, 1, 0, 1, 2, 3};
    auto& item = catalog.parts.front();
    auto status = kr::SnapshotStatus::Unknown;
    SECTION("stale") { catalog.date = 2026y/November/30; status = kr::SnapshotStatus::Stale; }
    SECTION("missing") { catalog.date = {}; }
    SECTION("future") { catalog.date = 2026y/December/29; }
    SECTION("mixed dates") { item.offer.stock_date = quote_end; }
    SECTION("wrong currency") { catalog.currency = "EUR"; }
    SECTION("missing fee") { catalog.top_setup_micros = -1; }
    SECTION("unknown tier") { item.tier = kr::FeederTier::Unknown; }
    SECTION("unknown packaging") { item.form = kr::SupplyForm::Unknown; }
    SECTION("insufficient stock after attrition") { item.offer.stock = 5; }
    SECTION("unknown side") { assembly.parts.front().layer.clear(); }
    SECTION("attrition overflow") { catalog.cut_tape_loss = maximum; }
    SECTION("feeder overflow") { catalog.extended_fee_micros = maximum; }
    SECTION("setup overflow") {
        assembly.parts.push_back(assembly.parts.front());
        assembly.parts.back().layer = "B.Cu";
        catalog.top_setup_micros = maximum;
    }
    const auto result = kr::calculate_assembly_cost(assembly, request, catalog);
    CHECK(result.snapshot_date == catalog.date);
    CHECK(result.snapshot_status == status);
    CHECK_FALSE(result.total_micros);
    CHECK_FALSE(result.refusal.empty());
}
