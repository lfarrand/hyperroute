// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct VariantCostPart {
    std::string manufacturer, order_code, package;
    auto operator<=>(const VariantCostPart&) const = default;
};

// All amounts use millionths of one currency unit. A missing price has no value.
struct VariantCostBreak {
    std::int64_t from_quantity = 0;  // Inclusive. The price applies to the full order.
    std::optional<std::int64_t> unit_price_micros;
};

struct VariantCostOffer {
    VariantCostPart part;
    std::string channel, offer_id, currency;
    bool public_stock = false;
    std::chrono::year_month_day stock_date{};
    std::int64_t stock = 0;
    std::int64_t minimum_order = 1;
    std::int64_t pack_size = 1;
    std::vector<VariantCostBreak> breaks;
};

struct VariantCostRequest {
    std::int64_t boards = 0;
    std::string channel, currency;
    // Both dates are inclusive. The stock date is the date of the local quote.
    std::chrono::year_month_day oldest_quote{}, as_of{};
};

enum class FeederTier { Unknown, Basic, Extended };
enum class SupplyForm { Unknown, CutTape, Reel };
enum class SnapshotStatus { Unknown, Current, Stale };

struct FeederOffer {
    VariantCostOffer offer;
    FeederTier tier = FeederTier::Unknown;
    SupplyForm form = SupplyForm::Unknown;
};

struct AssemblyCatalog {
    std::chrono::year_month_day date{};
    std::string channel, currency;
    std::vector<FeederOffer> parts;
    // Fixed spare pieces per distinct part. Apply before MOQ and pack rounding.
    std::int64_t cut_tape_loss = -1, reel_loss = -1;
    std::int64_t extended_fee_micros = -1;
    std::int64_t top_setup_micros = -1, bottom_setup_micros = -1;
};

struct VariantCostLine {
    VariantCostPart part;
    std::vector<std::string> references;
    std::string offer_id, currency;
    std::chrono::year_month_day stock_date{};
    std::int64_t required = 0, ordered = 0, excess = 0;
    std::optional<VariantCostBreak> price_break;
    std::optional<std::int64_t> subtotal_micros;
    std::string refusal;
    FeederTier tier = FeederTier::Unknown;
    SupplyForm form = SupplyForm::Unknown;
    std::int64_t attrition = 0, feeder_micros = 0;
};

struct VariantCostReport {
    std::string variant;
    VariantCostRequest request;
    std::vector<VariantCostLine> lines;
    std::optional<std::int64_t> total_micros;  // Absent if the report is incomplete.
    std::string refusal;
    std::chrono::year_month_day snapshot_date{};
    SnapshotStatus snapshot_status = SnapshotStatus::Unknown;
    std::int64_t top_setup_micros = 0, bottom_setup_micros = 0;
};

// The catalog fees use the requested currency. Each selected quote must
// have the snapshot date. A stale or incomplete estimate has no total.
VariantCostReport calculate_assembly_cost(const AssemblyVariantReport& assembly,
                                          const VariantCostRequest& request,
                                          const AssemblyCatalog& catalog);

// Give one public offer per part and channel. The ID identifies one stock record
// within that channel. The order code is the effective manufacturer part number.
VariantCostReport calculate_variant_cost(const AssemblyVariantReport& assembly,
                                         const VariantCostRequest& request,
                                         const std::vector<VariantCostOffer>& offers);

}  // namespace kr
