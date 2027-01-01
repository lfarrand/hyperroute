// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/router.hpp"

#include <functional>

namespace kr {

enum class SpanStatus { Witness, Inconclusive, SearchLimitReached, Cancelled };
enum class ViaNeed { Unknown, ForcedByPads, FixedOnSpan, MovableBlocker, Removable };

struct SpanSelection {
    bool via;
    std::size_t index;  // Index in the native segment or via array.
};

struct SpanHit {
    std::string object, rule, layer, net;
    int index = -1;  // Board index or byte offset of a custom constraint.
    double distance_um = 0, required_um = 0, shortfall_um = 0;
    bool locked = false, necessary = false;
    bool operator==(const SpanHit&) const = default;
};

struct SpanWitness {
    SpanSelection selected{};
    std::string source_sha256, project_sha256, rules_sha256, net, reason;
    SpanStatus status = SpanStatus::Inconclusive;
    ViaNeed via = ViaNeed::Unknown;
    int expansions = 0, limit = 0;
    RoutedWire candidate;  // Router coordinates in um. Positive Y points up.
    std::vector<SpanHit> hits;
    std::vector<std::string> order;
    double before_um = 0, after_um = 0;
    // Only a complete, verified native image can go to the copper review.
    std::optional<std::string> replacement;
    std::string summary() const;
};

// Replay with the same source bytes, selection and expansion limit.
SpanWitness explain_span(const GuiDesign&, SpanSelection, int limit = 20000,
                         const std::function<bool()>& cancel = {}, int threads = 1);

// Reject stale inputs, changed evidence and partial results.
bool replay_span(const GuiDesign&, const SpanWitness&);

}  // namespace kr
