// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/portfolio_pareto.hpp"
#include "copper_connected.hpp"

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>
#include <tuple>

namespace kr {
namespace {

std::vector<PortfolioCandidate> completed_attempts(const PortfolioReport& report) {
    std::vector<PortfolioCandidate> candidates;
    for (const auto& attempt : report.attempts) candidates.push_back({attempt, true});
    return candidates;
}

bool eligible(const PortfolioCandidate& candidate) {
    const auto& a = candidate.attempt;
    // Check the scaled value before llround. 2^63 is the first invalid positive
    // integer and is exactly representable even when double cannot hold INT64_MAX.
    return candidate.verified && !a.stopped_early && a.violations == 0 && a.index >= 0 &&
           a.routed >= 0 && a.routed <= a.connections && a.vias >= 0 &&
           a.track_mm >= 0 && a.track_mm * 1'000'000.0 < 0x1p63;
}

void write_choice(std::ostream& out, const PortfolioChoice& choice) {
    out << "{\"attempt_index\":" << choice.attempt_index
        << ",\"open_connections\":" << choice.open_connections
        << ",\"via_count\":" << choice.via_count
        << ",\"wirelength_nm\":" << choice.wirelength_nm
        << ",\"is_default_selection\":" << std::boolalpha << choice.is_default_selection << '}';
}

}  // namespace

bool portfolio_copper_connected(const Board& board, const RouteResult& result) {
    if (result.nets.size() != board.nets.size()) return false;
    for (std::size_t i = 0; i < result.nets.size(); ++i) {
        const auto& net = result.nets[i];
        // Fanout counts pad-to-plane stubs, not connections between pads.
        if (net.connections > 0 && net.complete() && !net.fanout &&
            !detail::copper_connected(board, result, static_cast<int>(i), true, true)) return false;
    }
    return true;
}

PortfolioPareto::PortfolioPareto(const PortfolioReport& report)
    : PortfolioPareto(completed_attempts(report)) {}

PortfolioPareto::PortfolioPareto(std::span<const PortfolioCandidate> candidates) {
    const PortfolioAttemptReport* best = nullptr;
    std::vector<PortfolioChoice> choices;
    for (const auto& candidate : candidates) {
        if (!eligible(candidate)) continue;
        const auto& a = candidate.attempt;
        if (!best || portfolio_better(a, *best)) best = &a;
        choices.push_back({a.index, a.connections - a.routed, a.vias,
                           std::llround(a.track_mm * 1'000'000.0), false});
    }
    if (!best) return;
    for (auto& choice : choices) {
        if (choice.attempt_index == best->index) {
            choice.is_default_selection = true;
            automatic_ = choice;
        }
    }
    reset();

    // Every possible dominator sorts before its target. Equal triples keep the
    // lowest attempt index, even if the automatic ranking prefers another.
    const auto key = [](const PortfolioChoice& c) {
        return std::tuple(c.open_connections, c.via_count, c.wirelength_nm, c.attempt_index);
    };
    std::sort(choices.begin(), choices.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });
    for (const auto& choice : choices) {
        const auto covers = [&](const PortfolioChoice& prior) {
            return prior.via_count <= choice.via_count && prior.wirelength_nm <= choice.wirelength_nm;
        };
        if (std::none_of(frontier_.begin(), frontier_.end(), covers)) frontier_.push_back(choice);
    }
}

bool PortfolioPareto::select(std::size_t row) {
    if (row >= frontier_.size()) return false;
    selected_ = frontier_[row];
    return true;
}

std::string PortfolioPareto::summary_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"pareto_size\":" << frontier_.size() << ",\"automatic\":";
    if (automatic_) write_choice(out, *automatic_);
    else out << "null";
    out << ",\"frontier\":[";
    for (std::size_t i = 0; i < frontier_.size(); ++i) {
        if (i) out << ',';
        write_choice(out, frontier_[i]);
    }
    out << "]}";
    return out.str();
}

}  // namespace kr
