// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/fab_padstack.hpp"

#include <cstdint>
#include <string_view>

namespace kr {

// The .hrpad unit is one nanometre. Layers are ordered front to back.
// The default land is circular. The ring excludes route and via copper independently.
struct HrPadLayer {
    bool plane{};
    int diameter_nm{}, antipad_nm{}, spokes{}, spoke_width_nm{}, angle_deg{};
    int ring_inner_nm{}, route_outer_nm{}, via_outer_nm{}; // zero outer disables that ring
    // Optional outer-face overrides. Omitted values inherit the common settings.
    std::optional<int> mask_expansion_nm{}, paste_ppm{};
    // Set both fields for a chamfered rectangle. diameter_nm then gives the width.
    int height_nm{}, chamfer_nm{};
    std::string shape() const { return chamfer_nm ? "roundrect" : "circle"; }
    Shape copper(Vec2 center_um, double rotation_deg = 0) const;
    bool operator==(const HrPadLayer&) const = default;
    bool blocks(bool via, double center_distance_nm, double radius_nm) const;
};
struct HrPad {
    std::string id;
    int revision{}, drill_nm{}, plating_nm{}, mask_expansion_nm{}, paste_ppm{};
    int backdrill_nm{}, stop_layer{}; // Zero diameter disables the secondary drill.
    FabFace entry = FabFace::Back;
    std::vector<HrPadLayer> layers;
    bool operator==(const HrPad&) const = default;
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
    std::int64_t mask_diameter_nm{}, paste_diameter_nm{};
    int barrel_nm{};
    bool operator==(const PadSection&) const = default;
};

// A project key identifies one KiCad board. Keep the original bytes for undo.
using HrPadBoards = std::map<std::string, std::string>;
struct HrPadRules {
    int min_ring_nm = 150000, min_clearance_nm = 200000;
    bool operator==(const HrPadRules&) const = default;
};

struct HrPadDiff {
    std::string board, board_sha256;
    PadBinding before, after;
    std::string original_pad, proposed_pad;
    bool operator==(const HrPadDiff&) const = default;
};

struct HrPadReview {
    HrPad before, after;
    std::vector<PadSection> old_layers, new_layers;
    HrPadRules rules;
    std::vector<HrPadDiff> changes;
    std::vector<std::string> holds;
    bool operator==(const HrPadReview&) const = default;
};

// Emit the owned fields of a KiCad thru_hole pad and its binding.
// Use layers.front().shape() after thru_hole. The caller supplies the instance metadata.
std::string hrpad_geometry(const HrPad&);
std::string hrpad_property(const HrPad&, std::string_view pin);

class HrPadLibrary {
  public:
    HrPadLibrary(std::vector<HrPad> definitions, HrPadBoards boards, HrPadRules rules = {});
    const HrPadBoards& boards() const { return live_.boards; }
    const std::map<std::string, HrPad>& definitions() const { return live_.pads; }
    const HrPad& definition(const std::string& id) const { return live_.pads.at(id); }
    std::vector<std::string> verify() const;
    HrPadReview preview(const HrPad& draft) const;
    // Rebuild the diff and DRC from immutable inputs. No waiver path.
    bool approve(const HrPadReview& reviewed);
    bool rollback();

  private:
    struct State {
        std::map<std::string, HrPad> pads;
        HrPadBoards boards;
    };
    HrPadReview stage(const HrPad& draft, State& next) const;
    State live_;
    std::optional<State> previous_;
    HrPadRules rules_;
};

} // namespace kr
