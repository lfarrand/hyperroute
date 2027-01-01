// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <compare>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace kr::dfx {

enum class Kind { Trace, Copper, Pad, Via, Hole, MaskOpening, Silk, Thermal, Probe, Body, Zone };
enum class Defect { AcidTrap, CopperSliver, MaskDam, SilkOverlap, StarvedThermal, ProbeClearance };

// Supply a zone polygon clipped to the board. Include polygonal cutouts.
// Set solid_pad for a same-net pad that does not need thermal relief.
struct Relief {
    double clearance_um = 200, gap_um = 250, width_um = 300, min_thickness_um = 200;
    int priority = 0;
    bool solid_pad = false;
    bool operator==(const Relief&) const = default;
};

// Supply the current rendered solids in board um. The layer is the physical
// inspection face, e.g. silk, mask and exposed pads share the same face.
// Expand through features onto each applicable face with distinct IDs.
struct Feature {
    std::string id, layer, net;
    Kind kind;
    Shape solid; // trace capsule, probe keepout disc, or actual outline
    double height_um = 0;
    // For a thermal, the surviving bridge centrelines and half-widths from
    // the land to the plane, before subtracting unsaved foreign copper.
    std::vector<Shape> spokes{};
    Relief relief{};
    std::string probe_target{}; // Exempt only this probe's own landing feature.
};

struct Rules {
    double min_angle_deg = 60;
    double min_copper_sliver_um = 90;
    double min_mask_dam_um = 100;
    int min_thermal_spokes = 2;
    double min_thermal_width_um = 150;
    double thermal_clearance_um = 0;
    double tall_body_um = 4000;
    double probe_margin_um = 0;
};

struct Finding {
    Defect defect;
    std::string first, second, layer;
    double x_um, y_um, measured, required;
    bool bridge_width = false; // Distinguish a width deficit from a spoke count.
    auto operator<=>(const Finding&) const = default;

    double x_mm() const { return x_um / 1000; }
    double y_mm() const { return y_um / 1000; }
    std::string_view citation() const;
    // Centre the camera on the witness. Do not fit the entire track or zone.
    Box jump_mm() const { return Box{x_mm(), y_mm(), x_mm(), y_mm()}.inflated(0.5); }
};

struct Transaction {
    std::vector<Feature> put;
    std::vector<std::string> erase{};
};

class LiveEngine {
  public:
    explicit LiveEngine(Rules rules = {});
    // Apply an unsaved transaction atomically. Old and new bounds participate.
    // The complete report includes suppressed findings. Filter them for display.
    const std::vector<Finding>& refresh(const Transaction&, unsigned workers = 1);
    const std::vector<Finding>& findings() const { return findings_; }
    std::size_t inspected() const { return inspected_; }
    bool suppress(const Finding&);
    bool suppressed(const Finding& f) const { return suppressed_.contains(f); }
    bool restore(const Finding& f) { return suppressed_.erase(f) != 0; }

  private:
    using Ids = std::set<std::string>;
    using Tile = std::pair<int, int>;
    Rules rules_;
    std::map<std::string, Feature> scene_;
    std::map<Tile, Ids> tiles_;
    std::vector<Finding> findings_;
    std::set<Finding> suppressed_;
    std::size_t inspected_ = 0;
};

// Exhaustive reference. This path does not use the live index or dirty bounds.
std::vector<Finding> full_dfx(const std::vector<Feature>& scene, Rules rules = {}, unsigned workers = 1);

} // namespace kr::dfx
