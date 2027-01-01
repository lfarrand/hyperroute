// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/hrpad_library.hpp"

namespace kr {
struct PadChange {
    PadBinding before, after;
    bool shifted, pin_dropped, undersized, clearance_hold;
    bool operator==(const PadChange&) const = default;
};

class PadstackEditor {
  public:
    // A controller owns a library and its bound footprint instances. All bindings
    // must match their initial content. Editing a copy never changes the live state.
    PadstackEditor(std::vector<HrPad> library, std::vector<PadBinding> bindings, int floor_nm);
    static std::vector<PadSection> section(const HrPad&);
    using Locations = std::map<std::pair<std::string, std::string>, PadLocation>; // footprint, old pin
    std::vector<PadChange> preview(const HrPad& draft, const Locations& moves = {}) const;
    bool apply(const HrPad& draft, const std::vector<PadChange>& approved);
    bool undo();
    const HrPad& definition(const std::string& id) const { return state_.library.at(id); }
    const std::vector<PadBinding>& bindings() const { return state_.bindings; }

  private:
    struct State {
        std::map<std::string, HrPad> library;
        std::vector<PadBinding> bindings;
    };
    State state_;
    std::optional<State> previous_;
    int floor_;
};

} // namespace kr
