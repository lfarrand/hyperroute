// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// One instance per local profile. Suggestions are display data only. The host
// maps stable IDs to its shortcuts and rechecks availability before dispatch.
class LocalCommandPredictor {
public:
    enum class Mode { PCB_2D, SCHEMATIC, VIEW_3D, REVIEW };
    enum class Selection { NONE, COMPONENT, TRACK, DIFF_PAIR, PAD, DRC_VIOLATION, ZONE };
    enum class Tool { SELECT, ROUTE, PLACE, WIRE, MEASURE };

    struct State {
        Mode mode = Mode::PCB_2D;
        Selection selection = Selection::NONE;
        Tool tool = Tool::SELECT;
        bool operator==(const State&) const = default;
    };

    struct Context {
        State state;
        // Snapshot just before the action. An empty allowlist permits nothing.
        std::span<const std::string_view> enabled;
        bool can_undo = false, can_redo = false;
        // Oldest first. Start each session with both empty. The host can thus
        // replay a held-out session without training on the evaluation data.
        std::string_view prev_2 = {}, prev_1 = {};
    };

    struct Suggestion {
        std::string_view command_id, label; // static lifetime
        std::uint32_t score;
        std::vector<std::string> reasons;
        bool operator==(const Suggestion&) const = default;
    };

    static constexpr std::size_t max_entries = 256;
    static constexpr std::size_t max_json_bytes = 32 * 1024;

    // Stable tokens for mapping to host commands. Intersect with the current
    // command map before supplying Context::enabled.
    static std::span<const std::string_view> command_ids();

    // Learning and restore are off by default. Opting out also clears history.
    void set_history_enabled(bool enabled);
    void clear_history();
    // Call only for a successful user action. Unknown IDs are never retained.
    bool record(const Context& context, std::string_view command_id);
    // Empty or whitespace-only queries return at most five suggestions.
    std::vector<Suggestion> suggest(const Context& context, std::string_view query = {},
                                    std::size_t k = 5) const;

    // The caller owns storage and deletion of any exported snapshots.
    std::string history_json() const;
    bool restore_history(std::string_view json); // transactional, false on invalid input

private:
    struct Transition {
        State state;
        std::string_view prev_2, prev_1, next; // interned catalogue IDs only
        bool intern_previous();
        bool operator==(const Transition&) const = default;
    };
    struct Entry {
        Transition transition;
        std::uint32_t count, recent;
    };
    bool history_enabled_ = false;
    std::vector<Entry> history_; // least recently observed first
};

} // namespace kr
