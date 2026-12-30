// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_watch_review_pack.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_coach {

struct Region {
    double left = 0, top = 0, right = 0, bottom = 0;  // Board frame, mm.
};

struct View {
    std::string board_sha256, active_layer;
    Region viewport_mm;
    std::size_t max_visible_hints = 5;
};

// Capture at check/inference time. A fingerprint distinguishes edits inside
// an unchanged bounding box. Leave layer empty for board-wide observations.
struct Target {
    std::string board_sha256, net_name, ref, layer, geometry_fingerprint;
    Region region_mm;
};

struct Prediction {
    Target target;
    double conflict_prob = 0;
    std::string model_pack_id;
};

enum class Severity { advisory = 1, warning = 2, error = 3 };
enum class Provenance { TIER2_CONFLICT_PREDICTION, VERIFIED_RULE_FINDING, CITED_DATASHEET };
enum class Kind {
    clearance, split_plane_crossing, narrow_trace, thermal_hotspot, missing_decoupling,
    unverified_datasheet, missing_return_via, other
};

struct Measurement {
    double measured = 0, limit = 0;
    std::string unit;
    enum class Bound { minimum, maximum, target } bound = Bound::minimum;
};

// Local evidence already verified by the caller. Match both part and rule.
struct Citation {
    std::string ref, rule, document, document_sha256;
    int page = 0;
};

struct Finding {
    Target target;
    std::string domain, rule;  // DRC, ERC, DFM, SI, EMC or Thermal and the exact rule ID.
    Kind kind = Kind::other;
    Severity severity = Severity::warning;
    std::optional<Measurement> measurement;
    std::optional<Citation> datasheet;
    std::string consequence;  // For other rules, one trusted sentence without the final period.
};

// Feed verified coach findings into the same debounced pass as the board
// checks. Render only AiWatchController::inline_pills in ambient mode.
// Coach::refresh remains the expandable, explicitly opened inspection list.
void submit_watch_findings(AiWatchController::Pass& pass, const View& view,
                           std::span<const Finding> findings);

struct MemoryNote {
    std::string board_sha256, net_name, ref, text;
};

struct Hint {
    std::string hint_key;
    Target target;
    Severity severity = Severity::advisory;
    Provenance provenance = Provenance::TIER2_CONFLICT_PREDICTION;
    double confidence = 0, score = 0;
    std::string label, model_pack_id;
    std::vector<std::string> notes;
};

struct Counts {
    std::size_t inputs = 0, stale = 0, invalid = 0, no_conflict = 0, outside_view = 0;
    std::size_t duplicates = 0, dismissed = 0, capped = 0;
};

struct Snapshot {
    std::string board_sha256;
    bool stale = false;  // Some input was stale. Visible hints are always current.
    std::vector<Hint> hints;
    std::set<std::string> dismissed_keys;
    Counts counts;
};

// Refresh takes the latest complete batches. It never runs a model or waits
// for a check. Predictions have warning weight, verified findings have unit
// confidence, and clipped pins have half weight. Persist dismissed_keys
// in local Project Memory between sessions.
class Coach {
public:
    explicit Coach(std::set<std::string> dismissed_keys = {});
    void dismiss_hint(std::string hint_key);
    void enable_hint(const std::string& hint_key);
    Snapshot refresh(const View& view, std::span<const Prediction> predictions,
                     std::span<const Finding> findings, std::span<const MemoryNote> notes = {}) const;

private:
    std::set<std::string> dismissed_;
};

enum class Fix { none_manual_required, adjust_clearance_or_move, reroute_around_split,
                 widen_trace, add_stitching_via };

struct PreviewFixAction {
    Fix kind = Fix::none_manual_required;
    Target target;
    std::string domain, rule;
    // Recheck at click time. This is a request for a preview only.
    bool available_for(std::string_view current_board_sha256) const;
};

struct Card {
    bool stale = false, missing_datasheet = true, prose_fallback = false;
    std::string hint_key, explanation;
    Severity severity = Severity::advisory;
    std::optional<Citation> citation;
    PreviewFixAction preview_fix;
};

// Only on explicit selection, outside refresh. Local prose must match one of
// the supplied grounded phrasings exactly, including units and bound direction.
using OfflineProse = std::function<std::string(std::string_view, std::string_view)>;
Card explain(std::string_view current_board_sha256, const Finding& finding,
             const OfflineProse& prose = {});
std::string to_json(const Snapshot& snapshot, std::span<const Card> cards = {});

}  // namespace kr::ai_coach
