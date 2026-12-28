// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Revision-bound local board search index and query engine (plan item 418).
//
// Rules:
//  * Build one immutable index per board revision in memory. Do not read files from disk.
//  * Support incremental per-keystroke queries across parts, references, values,
//    manufacturer part numbers, footprints, nets, pins, rules, coordinates, and audit results.
//  * Accept millimetres (mm), mils (mil), and micrometres (um) for coordinate queries and ranges.
//  * Cancel earlier queries with an atomic generation counter and break ties by object identity.
//  * Reject stale-revision hits so a search result cannot select an old object.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kr/finding_order.hpp"
#include "kr/geometry.hpp"
#include "kr/gui_document.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

inline constexpr double kBoardSearchUmPerMm = 1000.0;
inline constexpr double kBoardSearchUmPerMil = 25.4;

enum class BoardLengthUnit : std::uint8_t {
    Millimetres = 0,
    Mils = 1,
    Micrometres = 2,
};

enum class BoardObjectKind : std::uint8_t {
    Part = 0,
    Pin = 1,
    Net = 2,
    Rule = 3,
    AuditResult = 4,
};

const char* board_object_kind_name(BoardObjectKind kind);

enum class BoardSearchCategory : std::uint8_t {
    Part = 0,
    Reference = 1,
    Value = 2,
    Mpn = 3,
    Footprint = 4,
    Net = 5,
    Pin = 6,
    Rule = 7,
    Coordinate = 8,
    AuditResult = 9,
};

inline constexpr std::size_t kBoardSearchCategoryCount = 10;

using BoardSearchCategoryMask = std::uint32_t;

constexpr BoardSearchCategoryMask board_search_category_bit(BoardSearchCategory category) {
    return static_cast<BoardSearchCategoryMask>(1u) << static_cast<std::uint8_t>(category);
}

inline constexpr BoardSearchCategoryMask kBoardSearchAllCategories =
    (static_cast<BoardSearchCategoryMask>(1u) << kBoardSearchCategoryCount) - 1u;

const char* board_search_category_name(BoardSearchCategory category);
std::optional<BoardSearchCategory> parse_board_search_category(std::string_view token);

struct BoardCoordRange {
    std::optional<double> min_x_um = std::nullopt;
    std::optional<double> max_x_um = std::nullopt;
    std::optional<double> min_y_um = std::nullopt;
    std::optional<double> max_y_um = std::nullopt;

    bool empty() const {
        return !min_x_um && !max_x_um && !min_y_um && !max_y_um;
    }

    bool is_contradictory() const {
        return (min_x_um && max_x_um && *min_x_um > *max_x_um) ||
               (min_y_um && max_y_um && *min_y_um > *max_y_um);
    }

    bool operator==(const BoardCoordRange&) const = default;
};

struct BoardCoordPointQuery {
    Vec2 target_um{0.0, 0.0};
    double radius_um = 1000.0;

    bool operator==(const BoardCoordPointQuery& other) const {
        return target_um.x == other.target_um.x &&
               target_um.y == other.target_um.y &&
               radius_um == other.radius_um;
    }
};

// Parse one length with mm, mil, mils, or um units into micrometres.
// Use default_unit when text has no unit suffix.
std::optional<double> parse_board_length_um(
    std::string_view text,
    BoardLengthUnit default_unit = BoardLengthUnit::Millimetres);

// Parse one axis range such as "10mm..20mm", "400mil..800mil", ">=10mm", or "<=500mil".
bool parse_board_axis_range_um(
    std::string_view text,
    std::optional<double>& min_um,
    std::optional<double>& max_um,
    BoardLengthUnit default_unit = BoardLengthUnit::Millimetres);

// Parse a 2D coordinate box such as "0mm,0mm..50mm,30mm" or "0,0..2000,1200mil".
std::optional<BoardCoordRange> parse_board_box_range_um(
    std::string_view text,
    BoardLengthUnit default_unit = BoardLengthUnit::Millimetres);

// Parse a coordinate point such as "@10mm,20mm", "400mil,800mil", or "@10mm,20mm,2mm".
std::optional<BoardCoordPointQuery> parse_board_coord_point_um(
    std::string_view text,
    double default_radius_um = 1000.0,
    BoardLengthUnit default_unit = BoardLengthUnit::Millimetres);

// Selection target for the canvas and inspector, bound to one board revision.
struct BoardSelectionTarget {
    std::uint64_t revision_id = 0;
    BoardObjectKind kind = BoardObjectKind::Part;
    std::string object_key{};
    std::size_t primary_index = 0;
    std::size_t secondary_index = 0;
    int finding_number = 0;
    int finding_member = 0;
    std::string uuid{};
    std::size_t byte_start = 0;
    bool has_position = false;
    Vec2 position_um{0.0, 0.0};
    Box bbox_um{};

    bool operator==(const BoardSelectionTarget& other) const {
        return revision_id == other.revision_id &&
               kind == other.kind &&
               object_key == other.object_key &&
               primary_index == other.primary_index &&
               secondary_index == other.secondary_index &&
               finding_number == other.finding_number &&
               finding_member == other.finding_member &&
               uuid == other.uuid &&
               byte_start == other.byte_start &&
               has_position == other.has_position &&
               position_um.x == other.position_um.x &&
               position_um.y == other.position_um.y &&
               bbox_um.x0 == other.bbox_um.x0 &&
               bbox_um.y0 == other.bbox_um.y0 &&
               bbox_um.x1 == other.bbox_um.x1 &&
               bbox_um.y1 == other.bbox_um.y1;
    }
};

// One immutable indexed object in a board revision.
struct BoardSearchItem {
    std::uint32_t item_id = 0;
    BoardObjectKind kind = BoardObjectKind::Part;
    std::string object_key;
    std::string label;
    std::string detail;

    std::string reference;
    std::string value;
    std::string mpn;
    std::string footprint;
    std::string pin_number;
    std::string pin_function;
    std::string pin_type;
    std::string net_name;
    std::vector<std::string> nets;
    std::vector<std::string> layers;
    std::string rule_kind;
    std::string rule_severity;
    std::string rule_condition;
    std::string finding_code;
    std::string finding_check;
    std::string finding_severity;
    std::string finding_other;
    std::string finding_message;

    std::size_t primary_index = 0;
    std::size_t secondary_index = 0;
    int finding_number = 0;
    int finding_member = 0;
    std::string uuid;
    std::size_t byte_start = 0;

    bool has_position = false;
    Vec2 position_um{0.0, 0.0};
    Box bbox_um{};
};

struct BoardSearchFieldTerm {
    BoardSearchCategory field = BoardSearchCategory::Part;
    std::string term;

    bool operator==(const BoardSearchFieldTerm&) const = default;
};

struct BoardSearchQuery {
    std::string text{};
    BoardSearchCategoryMask categories = kBoardSearchAllCategories;
    std::string layer_filter{};
    std::string net_filter{};
    std::optional<BoardCoordRange> coord_range = std::nullopt;
    std::optional<BoardCoordPointQuery> coord_point = std::nullopt;
    BoardLengthUnit default_unit = BoardLengthUnit::Millimetres;
    double default_coord_radius_um = 1000.0;
    std::size_t max_results = 0;
    bool include_all_when_blank = false;
};

struct BoardSearchParsedQuery {
    BoardSearchCategoryMask categories = kBoardSearchAllCategories;
    std::vector<std::string> text_terms;
    std::vector<BoardSearchFieldTerm> field_terms;
    std::vector<std::string> layer_filters;
    std::vector<std::string> net_filters;
    std::optional<BoardCoordRange> coord_range;
    std::optional<BoardCoordPointQuery> coord_point;
    bool has_any_constraint = false;
};

// Parse raw text and combine it with explicit filters in query.
BoardSearchParsedQuery parse_board_search_query(const BoardSearchQuery& query);

// Cooperative cancellation token checked during candidate merge, evaluation, and sort.
struct BoardSearchCancelToken {
    const std::atomic<std::uint64_t>* active_generation = nullptr;
    std::uint64_t expected_generation = 0;
    const std::atomic<bool>* stop_flag = nullptr;

    bool is_cancelled() const {
        if (stop_flag != nullptr && stop_flag->load(std::memory_order_acquire)) {
            return true;
        }
        if (active_generation != nullptr &&
            active_generation->load(std::memory_order_acquire) != expected_generation) {
            return true;
        }
        return false;
    }
};

struct BoardSearchHit {
    std::uint64_t revision_id = 0;
    std::uint32_t item_id = 0;
    BoardObjectKind kind = BoardObjectKind::Part;
    BoardSearchCategory matched_category = BoardSearchCategory::Part;
    int score = 0;
    std::string object_key;
    std::string label;
    std::string detail;
    BoardSelectionTarget target;

    bool operator==(const BoardSearchHit&) const = default;
};

struct BoardSearchResult {
    std::uint64_t revision_id = 0;
    std::uint64_t query_generation = 0;
    bool cancelled = false;
    bool stale = false;
    std::size_t total_matches = 0;
    std::size_t candidates_evaluated = 0;
    std::vector<BoardSearchHit> hits;
};

struct BoardSearchBuildInput {
    std::uint64_t revision_id = 0;
    const KiCadPcb* pcb = nullptr;
    const KiCadDesignRules* rules = nullptr;
    std::string_view raw_dru_text;
    const FindingOrder* finding_order = nullptr;
    std::span<const FindingRecord> extra_findings;
    const std::map<std::size_t, std::string>* object_keys = nullptr;
};

class BoardSearchIndex {
public:
    // Build one immutable index from in-memory board data. Never reads files from disk.
    static std::shared_ptr<const BoardSearchIndex> build(const BoardSearchBuildInput& input);

    // Build one immutable index from a GuiSnapshot in memory. Never reads files from disk.
    static std::shared_ptr<const BoardSearchIndex> build_from_snapshot(
        const GuiSnapshot& snapshot,
        const FindingOrder* finding_order = nullptr,
        std::span<const FindingRecord> extra_findings = {});

    std::uint64_t revision_id() const { return revision_id_; }
    std::size_t item_count() const { return items_.size(); }
    std::size_t category_count(BoardSearchCategory category) const;
    const std::vector<BoardSearchItem>& items() const { return items_; }
    const BoardSearchItem* find_by_key(std::string_view object_key) const;

    // Run an indexed search with optional cooperative cancellation.
    BoardSearchResult search(const BoardSearchQuery& query,
                             const BoardSearchCancelToken* cancel = nullptr) const;

    // Run a full linear scan across all indexed items for exact parity verification.
    BoardSearchResult search_linear(const BoardSearchQuery& query,
                                    const BoardSearchCancelToken* cancel = nullptr) const;

    // Return the selection target only when hit belongs to this revision and object identity.
    std::optional<BoardSelectionTarget> resolve_selection(const BoardSearchHit& hit) const;

private:
    struct Impl;
    BoardSearchIndex() = default;

    std::uint64_t revision_id_ = 0;
    std::vector<BoardSearchItem> items_;
    std::shared_ptr<const Impl> impl_;
};

// Thread-safe session that binds live search queries and selection checks to the active revision.
class BoardSearchSession {
public:
    BoardSearchSession() = default;
    BoardSearchSession(const BoardSearchSession&) = delete;
    BoardSearchSession& operator=(const BoardSearchSession&) = delete;

    // Publish an immutable revision index and cancel earlier queries.
    // Return false and ignore the index when its revision is older than the active revision.
    bool publish_index(std::shared_ptr<const BoardSearchIndex> index);

    // Advance the active revision after an edit or reload, clear the old index, and cancel queries.
    void invalidate(std::uint64_t new_revision_id);

    // Clear the active board index and cancel all queries.
    void clear();

    std::uint64_t active_revision() const;
    std::uint64_t current_generation() const;
    std::shared_ptr<const BoardSearchIndex> active_index() const;

    // Start a new query generation and cancel earlier queries.
    std::uint64_t begin_query();

    // Cancel all active queries without changing the board revision.
    void cancel_queries();

    // Execute query with a generation token from begin_query().
    // Rejects stale revisions and returns cancelled=true if a newer query starts.
    BoardSearchResult run_query(const BoardSearchQuery& query,
                                std::uint64_t query_generation,
                                const std::atomic<bool>* extra_stop = nullptr) const;

    // Start a new generation and run query on the current active index.
    BoardSearchResult query_latest(const BoardSearchQuery& query) const;

    // Resolve selection only if hit matches the current active revision and object key.
    std::optional<BoardSelectionTarget> select_hit(const BoardSearchHit& hit) const;

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const BoardSearchIndex> index_;
    std::uint64_t active_revision_ = 0;
    mutable std::atomic<std::uint64_t> generation_{0};
};

}  // namespace kr
