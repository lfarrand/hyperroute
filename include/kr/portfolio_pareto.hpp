// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {

// Check completed pad-to-pad nets independently of the clearance verifier.
// An open net is allowed and contributes to the first objective.
bool portfolio_copper_connected(const Board& board, const RouteResult& result);

// For callers that collect attempts before the router builds its final report.
struct PortfolioCandidate {
    PortfolioAttemptReport attempt;
    bool verified = false;
};

struct PortfolioChoice {
    int attempt_index;  // Stable key for the route, independent of list position.
    int open_connections;
    int via_count;
    std::int64_t wirelength_nm;
    bool is_default_selection;
    bool operator==(const PortfolioChoice&) const = default;
};

// Item 280. One board per selector. The frontier contains one representative per
// metric triple, in order of open connections, via count, length and attempt index.
class PortfolioPareto {
public:
    explicit PortfolioPareto(std::span<const PortfolioCandidate> candidates);
    // The router calls verify_routes for every completed attempt in this report.
    explicit PortfolioPareto(const PortfolioReport& report);

    const std::vector<PortfolioChoice>& frontier() const { return frontier_; }
    // The automatic choice can lie outside the frontier. The router rounds to
    // micrometers for ties. Keep that choice separate from the exact set size.
    const std::optional<PortfolioChoice>& automatic() const { return automatic_; }
    const std::optional<PortfolioChoice>& selected() const { return selected_; }
    bool select(std::size_t row);  // An invalid row leaves the selection intact.
    void reset() { selected_ = automatic_; }

    // Embed one object under each board key. Exclude times and UI state.
    std::string summary_json() const;

private:
    std::vector<PortfolioChoice> frontier_;
    std::optional<PortfolioChoice> automatic_;
    std::optional<PortfolioChoice> selected_;
};

}  // namespace kr
