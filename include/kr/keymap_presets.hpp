// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class KeymapPreset {
    HyperRouteDefault, KiCad10, AltiumTwoKeyChords, EagleAliases,
    TwoKeyChordEda = AltiumTwoKeyChords, CommandAliasEda = EagleAliases
};

struct ChordHint {
    std::string key, command_id, label, category;
    bool operator==(const ChordHint&) const = default;
};

struct KeymapEvent {
    bool consumed = false;
    std::string command_id;
    bool operator==(const KeymapEvent&) const = default;
};

// Keys are physical strokes, e.g. "Ctrl+Shift+Z". Aliases are sequences of
// letters. Pass monotonically increasing ticks, also when polling the HUD.
class Keymap {
  public:
    explicit Keymap(KeymapPreset preset = KeymapPreset::HyperRouteDefault, std::uint64_t timeout = 60,
                    bool command_primary = false);
    void select(KeymapPreset preset); // Clears overrides and any pending prefix.
    KeymapPreset preset() const { return preset_; }
    void set_timeout(std::uint64_t ticks);
    std::uint64_t timeout() const { return timeout_; }
    KeymapEvent press(std::string_view key, std::uint64_t tick, bool text_input_focused = false);
    std::vector<ChordHint> hints(std::uint64_t tick);
    std::string_view prefix(std::uint64_t tick);
    void cancel() { current_ = 0; }

    // Replace overrides atomically. Object keys are command ids and values
    // are stroke arrays. An empty array unbinds. Invalid input throws
    // invalid_argument naming the conflicting commands where applicable.
    void import_json(std::string_view);
    std::string export_json() const;
    const auto& bindings() const { return bindings_; }

  private:
    using Bindings = std::map<std::string, std::vector<std::string>>;
    struct Node {
        std::map<std::string, std::size_t> children;
        std::string command, prefix;
        std::vector<ChordHint> hints;
    };
    void rebuild(KeymapPreset, Bindings);
    void expire(std::uint64_t tick);
    KeymapPreset preset_;
    std::uint64_t timeout_, last_ = 0;
    bool command_primary_; // Translate built-in Ctrl strokes to Cmd before applying overrides.
    std::size_t current_ = 0;
    Bindings bindings_, overrides_;
    std::vector<Node> nodes_;
};
} // namespace kr
