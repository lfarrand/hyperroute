// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

struct AntennaPin {
    std::string ref, number;
};

struct AntennaMatch {
    std::string ref, in, out;  // ordered from the antenna towards the radio
};

// Front-view dimensions relative to the antenna pad. A back placement reflects
// local X and reverses the layer order before the KiCad footprint rotation.
struct AntennaLayerRule {
    std::string layer;
    std::vector<Box> required_ground;
    std::vector<Box> forbidden_copper;
};

struct AntennaLayoutRule {
    std::string source, revision, units;  // local data sheet, "mm" or "um"
    std::optional<double> edge_y;         // signed local Y of the mounting edge
    double tolerance = 0;
    double return_margin = 0;             // beyond each edge of the feed
    // Include each board copper layer. Leave its boxes empty if unrestricted.
    std::vector<AntennaLayerRule> layers;
};

struct AntennaFeedRequest {
    AntennaPin antenna, radio;
    std::vector<AntennaMatch> matching;
    std::vector<std::string> ground_nets;
    struct Edge { Vec2 a_um, b_um; };
    std::optional<Edge> board_edge;  // world coordinates, parallel to the local X axis
    std::optional<AntennaLayoutRule> rule;
};

enum class AntennaIssue {
    MountingOffset, GroundExtent, ForbiddenCopper, Bend, WidthChange, PlaneGap, OneSidedGround, Junction
};

struct AntennaFinding {
    AntennaIssue kind;
    std::string layer, net, object;
    Vec2 position_um;
};

struct AntennaSection {
    std::string layer, net, reference_layer, equation;
    Vec2 position_um;
    double width_um;
    // 12 and 24 cells through the substrate. Delta is refined minus coarse.
    double model_ohm, coarse_ohm, refined_ohm, delta_ohm;
    double capacitance_f_per_m, air_capacitance_f_per_m;
};

struct AntennaFeedReport {
    std::string source, revision;
    std::optional<double> edge_y_um;
    std::vector<AntennaFinding> findings;
    std::vector<std::string> incomplete;
    std::vector<AntennaSection> sections;
    bool passed() const { return incomplete.empty() && findings.empty() && !sections.empty(); }
};

// Read-only layout and uniform, bare microstrip checks. No radiation or gain model.
AntennaFeedReport audit_antenna_feed(const KiCadPcb& pcb, const AntennaFeedRequest& request);

}  // namespace kr
