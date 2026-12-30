// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <map>
#include <string>

namespace kr::dfx {

enum class Kind { Trace, Copper, Pad, Via, Hole, MaskOpening, Silk, Thermal, Probe, Body };
enum class Defect { AcidTrap, CopperSliver, MaskDam, SilkOverlap, StarvedThermal, ProbeClearance };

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
    auto operator<=>(const Finding&) const = default;
};

struct Transaction {
    std::vector<Feature> put;
    std::vector<std::string> erase{};
};

class LiveEngine {
  public:
    explicit LiveEngine(Rules rules = {});
    // Apply an unsaved transaction atomically. Old and new bounds participate.
    const std::vector<Finding>& refresh(const Transaction&, unsigned workers = 1);
    const std::vector<Finding>& findings() const { return findings_; }
    std::size_t inspected() const { return inspected_; }

  private:
    Rules rules_;
    std::map<std::string, Feature> scene_;
    std::vector<Finding> findings_;
    std::size_t inspected_ = 0;
};

std::vector<Finding> full_dfx(const std::vector<Feature>& scene, Rules rules = {}, unsigned workers = 1);

} // namespace kr::dfx
