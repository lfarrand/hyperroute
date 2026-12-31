// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/fab_padstack.hpp"

#include <string_view>

namespace kr {

// The .hrpad unit is one nanometre. Layers are ordered front to back.
// The regular land is circular. The ring excludes route and via copper independently.
struct HrPadLayer {
    bool plane{};
    int diameter_nm{}, antipad_nm{}, spokes{}, spoke_width_nm{}, angle_deg{};
    int ring_inner_nm{}, route_outer_nm{}, via_outer_nm{}; // zero outer disables that ring
    bool blocks(bool via, double center_distance_nm, double radius_nm) const;
};
struct HrPad {
    std::string id;
    int revision{}, drill_nm{}, plating_nm{}, mask_expansion_nm{}, paste_ppm{};
    int backdrill_nm{}, stop_layer{}; // Zero diameter disables the secondary drill.
    FabFace entry = FabFace::Back;
    std::vector<HrPadLayer> layers;
    std::string json() const;
    std::string sha256() const;
    static HrPad parse(std::string_view bytes);
};

struct PadLocation {
    std::string pin;
    int x_nm{}, y_nm{};
    bool operator==(const PadLocation&) const = default;
};
struct PadBinding {
    std::string footprint, padstack_id, sha256;
    PadLocation location;
    bool operator==(const PadBinding&) const = default;
};
struct PadSection {
    std::string layer;
    HrPadLayer land;
    int hole_nm; // Actual cut on this layer.
    double annular_nm;
};
struct PadChange {
    PadBinding before, after;
    bool shifted, pin_dropped, undersized;
};
struct PadWaiver {
    bool shift{}, drop_pin{}, small_ring{};
};

class PadstackEditor {
  public:
    // A controller owns a library and its bound footprint instances. All bindings
    // must match their initial content. Editing a copy never changes the live state.
    PadstackEditor(std::vector<HrPad> library, std::vector<PadBinding> bindings, int floor_nm);
    static std::vector<PadSection> section(const HrPad&);
    using Locations = std::map<std::pair<std::string, std::string>, PadLocation>; // footprint, old pin
    std::vector<PadChange> preview(const HrPad& draft, const Locations& moves = {}) const;
    bool apply(const HrPad& draft, const Locations& moves = {}, PadWaiver waiver = {});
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
