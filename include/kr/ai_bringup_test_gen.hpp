// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_hw_fw_copilot.hpp"
#include "kr/test_access_audit.hpp"
#include "kr/zone_refill_preview.hpp"

namespace kr::bringup {

enum class Stage { continuity, resistance, ramp, voltage, ripple, clock, reset, bus };

struct Step {
    Stage stage;
    Anchor at;
    std::string action;
};

struct Guide {
    std::vector<Step> steps;
    std::string json, markdown, python, html;
    std::vector<std::string> refusals; // No partial scripts or steps on failure.
};

// Rebuild evidence against this exact board. Never accept a cached pinout.
Guide generate(const Board&, const Database&, const std::vector<Firmware>&);

// Supply the text of the saved files. The BOM and approved limits are in Board.
struct BenchProject {
    std::string root_sheet;
    std::map<std::string, std::string> sheets;
    std::string pcb;
    std::vector<Firmware> firmware;
};

Guide generate_project(const BenchProject&, Board, const Database&);
// Use this lower level call only with a board from a checked schematic.
Guide generate_on_pcb(std::string_view pcb, Board, const Database&, const std::vector<Firmware>&);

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

struct FixtureAudit {
    TestAccessReport access;
    std::vector<std::string> uncovered;
    std::map<std::string, Proposal> proposals; // Key is the new footprint reference.
    std::string preview; // The exact board copy that passed DRC.
    std::string refusal;
};

// Use the original project and rule bytes. Never change the source board.
FixtureAudit audit_fixture(const ZoneRefillInput&, const Board&, const TestAccessOptions&,
                           const ZoneRefillRunner& = kicad_zone_runner());

} // namespace kr::bringup
