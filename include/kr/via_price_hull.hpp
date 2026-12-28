// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/portfolio_pareto.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

// Keep the pad groups of each attempt before the portfolio discards its copper.
// Use detail::joined_pad_groups(board, result) in board pad order. A count of
// open connections alone cannot identify the open pads.
struct ViaPriceVariant {
    PortfolioCandidate candidate;
    std::vector<int> pad_groups;
};

struct ViaPrice {
    std::int64_t num = 0;  // Reduced fraction in mm per via.
    std::int64_t den = 1;
    bool operator==(const ViaPrice&) const = default;
};

struct ViaPriceRange {
    PortfolioChoice choice;
    bool has_optimal_price = false;
    ViaPrice p_min{};
    std::optional<ViaPrice> p_max{};  // Absent upper limit means unbounded for a winner.
};

// Both limits are inclusive. Equal limits identify a tie at one price only.
struct ViaPriceTie {
    ViaPrice p_min;
    std::optional<ViaPrice> p_max;
    std::vector<int> attempts;
};

struct ViaPriceGroup {
    std::vector<ViaPriceRange> ranges;
    std::vector<ViaPriceTie> ties;
};

struct ViaPriceReport {
    std::vector<ViaPriceGroup> groups;
    std::string summary_json() const;
    std::string summary_text() const;
};

// Item 498. Supply the Item 280 selector and its candidates before Pareto pruning.
// The selector supplies only the automatic choice. Ignore ineligible attempts.
// Duplicate attempt IDs or missing pad group data for an eligible attempt
// throw std::invalid_argument.
ViaPriceReport via_price_hull(const Board& board, const PortfolioPareto& portfolio,
                              std::span<const ViaPriceVariant> variants);

}  // namespace kr
