// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

struct GerberView;

struct ReviewSources {
    std::filesystem::path board;
    // If this path is empty, use the board name for the optional root sheet.
    std::filesystem::path schematic;
    std::vector<std::filesystem::path> fabrication;
    bool partial_fabrication = false;
    void link(const GerberView& view);
};

enum class ReviewView { sheet, board, fabrication };
enum class ReviewState { not_run, passed, failed, skipped, incomplete, stale };
enum class ReviewCost { local, on_request };

struct ReviewMarker {
    ReviewView view;
    std::filesystem::path file;
    std::string object;  // Stable object key in the target view.
    std::string instance;  // Full sheet UUID path from item 421.
    std::string message;
    bool operator==(const ReviewMarker&) const = default;
};

struct ReviewOutcome {
    ReviewState state = ReviewState::not_run;
    std::vector<ReviewMarker> markers;
    std::string detail;
};

struct ReviewResult {
    std::uint64_t revision = 0;
    std::string digest;
    ReviewOutcome outcome;
};

struct ReviewInputs {
    std::filesystem::path board;
    std::map<std::string, std::filesystem::path> sheets;
    std::set<std::filesystem::path> fabrication;
    std::map<std::filesystem::path, std::string> bytes;
    std::string digest;
    std::string problem;
};

struct ReviewJob {
    std::uint64_t revision;
    std::set<std::string> scopes;
    ReviewInputs inputs;
};

enum class ReviewSelection { ready, missing_target, stale };
struct ReviewLink {
    ReviewSelection state;
    std::optional<ReviewMarker> target;
    std::string explanation;
};

// One owner processes events. Give the worker only the immutable job.
// Call take_job once after a group of events. Return the same ticket to finish.
class SaveReviewMarkers {
public:
    using Ticket = std::shared_ptr<const ReviewJob>;
    explicit SaveReviewMarkers(std::map<std::string, ReviewCost> scopes);
    void saved(ReviewSources sources);
    void changed();
    bool request(const std::string& scope);
    Ticket take_job();
    bool finish(const Ticket& ticket, std::map<std::string, ReviewOutcome> outcomes);
    std::uint64_t revision() const { return revision_; }
    const auto& results() const { return results_; }  // Keyed by check scope.
    ReviewLink select(const std::string& scope, std::uint64_t revision, const ReviewMarker& marker);

private:
    std::map<std::string, ReviewCost> scopes_;
    std::map<std::string, ReviewResult> results_;
    ReviewSources sources_;
    std::uint64_t revision_ = 0;
    std::string digest_;
    std::set<std::string> pending_;
    Ticket active_;
};

}  // namespace kr
