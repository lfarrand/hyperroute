// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/variant_cost.hpp"

#include <cstddef>
#include <map>
#include <set>

namespace kr {

using AssemblyPinMap = std::map<std::string, std::string>;  // Pin number to signal.

struct AssemblyApproval {
    AssemblyPinMap pins;
    // The fitted part is implicit. Only these other parts may replace it.
    std::set<VariantCostPart> alternates;
};

struct AssemblyBatch {
    std::string board;
    AssemblyVariantReport assembly;
    std::int64_t boards = 0;
    std::map<std::string, AssemblyApproval> by_reference;
};

struct AssemblyStockOffer {
    VariantCostOffer offer;
    AssemblyPinMap pins;
};

struct AssemblyOrder {
    std::chrono::year_month_day oldest_quote{}, as_of{};  // Inclusive.
    std::vector<AssemblyBatch> batches;
    std::vector<AssemblyStockOffer> offers;
    std::size_t search_limit = 1'000'000;
};

struct AssemblyDemand {
    std::string board, variant, reference;
    VariantCostPart fitted;
    std::int64_t required = 0, shortage = 0;
    // Index in purchases to number of units fitted from that purchase.
    std::map<std::size_t, std::int64_t> assigned;
};

struct AssemblyPurchase {
    std::string channel, offer_id;
    VariantCostPart part;
    std::chrono::year_month_day stock_date{};
    std::int64_t stock = 0, allocated = 0, ordered = 0;
};

enum class AssemblyStockStatus { Complete, Shortage, Invalid, Unknown };

struct AssemblyStockReport {
    AssemblyStockStatus status = AssemblyStockStatus::Invalid;
    std::string reason;
    std::vector<AssemblyDemand> demand;
    std::vector<AssemblyPurchase> purchases;
};

// Maximise the number of fitted units. Do not price or place an order.
// Invalid input and search exhaustion give no partial allocation.
AssemblyStockReport allocate_assembly_stock(const AssemblyOrder& order);
std::string format_assembly_stock_json(const AssemblyStockReport& report);

}  // namespace kr
