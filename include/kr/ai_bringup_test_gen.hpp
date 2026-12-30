// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_hw_fw_copilot.hpp"

namespace kr::bringup {

enum class Stage { continuity, resistance, ramp, voltage, ripple, clock, reset, bus };

struct Step {
    Stage stage;
    Anchor at;
    std::string action;
};

struct Guide {
    std::vector<Step> steps;
    std::string json, markdown, python;
    std::vector<std::string> refusals; // No partial scripts or steps on failure.
};

// Rebuild evidence against this exact board. Never accept a cached pinout.
Guide generate(const Board&, const Database&, const std::vector<Firmware>&);

struct Point {
    double x_mm, y_mm;
};

// Closed axis-aligned envelopes of existing pads, courtyards, keepouts,
// cutouts and copper. Empty layer excludes both faces. Supply conservative
// envelopes for curves. Existing probe pads are included automatically.
struct Obstacle {
    Point low, high;
    std::string layer;
};

// Exposed surface trace segments from the PCB. The audit samples candidate
// centres on their centre lines and checks every other net's copper.
struct Landing {
    std::string net, layer;
    Point centre;
};

struct Trace {
    std::string net, layer;
    Point start, end;
    double width_mm;
};

struct Layout {
    std::vector<Point> outline; // Simple polygon, implicit closing edge.
    std::vector<Obstacle> obstacles;
    std::vector<Trace> copper;
    double diameter_mm = 1, pitch_mm = 1.27, edge_mm = 0.5, clearance_mm = 0.25;
    bool complete = false; // Extractor confirms full obstacle and copper inventory.
};

struct Proposal {
    Landing site;
    double diameter_mm;
    double margin_mm; // Minimum surplus over all clearance and pitch constraints.
};

struct Coverage {
    std::map<std::string, Anchor> covered;
    std::vector<std::string> uncovered;
    std::vector<Proposal> proposals;
    bool geometry_valid = false;
    double fraction() const;
};

Coverage audit(const Board&, const Layout&);

} // namespace kr::bringup
