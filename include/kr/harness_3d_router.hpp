// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// All lengths and 3D coordinates are in mm. A branch is one physical run.
// Declare the common trunk once, with all the wires sharing its cross-section.
class Harness3dRouter {
public:
    struct Point {
        double x = 0, y = 0, z = 0;
    };
    struct Box {
        Point low, high;
    };
    enum class Hazard { solid, abrasion, sharp_edge, hot, flex };
    struct Obstacle {
        Box bounds; // A positive radius selects a vertical cylinder centered on bounds' XY midpoint.
        Hazard hazard = Hazard::solid;
        double temperature_c = 20;
        double cylinder_radius = 0;
    };
    enum class Signal { standard, shielded, hv_power, sensitive_analog, can, rf };
    struct Wire {
        double od = 1;
        Signal signal = Signal::standard;
        double insulation_max_c = 80;
    };
    struct Port {
        std::string node;
        Point normal{}; // Points from the connector into the run. Zero permits a free junction.
        double strain_relief = 0;
    };
    enum class Support { clip, p_clamp, grommet };
    struct Guide {
        Point entry, exit; // The open bore must be left free of solid geometry.
        double bore_od = 0;
        Support kind = Support::clip;
    };
    enum class Cover { braided_pet_sleeve, corrugated_conduit, heat_shrink,
                       spiral_wrap, high_temp_fiberglass, edge_grommet };
    struct Stock {
        double wall, g_per_m;
    };
    enum class Joint { ultrasonic_weld, crimp_butt, solder_sleeve };
    struct Lead {
        double station = 0; // Wire breakout distance along this trunk from its start.
        double copper_g_per_m = 1;
    };
    struct Splice {
        std::string id;
        Joint kind = Joint::ultrasonic_weld;
        std::vector<Lead> leads;
        std::optional<double> fixed_station{};
        double body_length = 4;
    };
    struct Branch {
        Port from, to;
        std::vector<Wire> wires;
        std::vector<Guide> guides{}; // Traversal order.
        std::vector<Splice> splices{}; // Required assembly order along the trunk.
        std::optional<Cover> sleeve{};
    };
    struct Enclosure {
        Box interior;
        std::map<std::string, Point> nodes;
        std::map<std::string, Branch> branches;
        std::map<std::size_t, double> packing; // Wire count -> occupied area fraction (0,1].
        // Replace nominal values with the selected stock's installed dimensions.
        std::map<Cover, Stock> stock{
            {Cover::braided_pet_sleeve, {0.4, 12}}, {Cover::corrugated_conduit, {1.2, 42}},
            {Cover::heat_shrink, {0.5, 16}}, {Cover::spiral_wrap, {0.8, 24}},
            {Cover::high_temp_fiberglass, {0.9, 31}}, {Cover::edge_grommet, {1.5, 55}}
        };
        std::vector<Obstacle> obstacles;
        std::vector<Point> waypoints; // Optional routing-channel vertices.
        double clearance = 0.5;
        double thermal_clearance = 10;
        double emi_clearance = 20;
        double protection_range = 5;
        double bend_keepout = 5;
        double stagger = 15; // Minimum splice center spacing.
        double splice_pitch = 1;
        std::size_t transition_limit = 50000; // Per leg and candidate bend radius.
    };

    struct Cut {
        Cover material;
        double added_od, g_per_m, length, grams;
    };
    struct Segment {
        Point start, end, center{}; // center is meaningful only on circular arcs.
        double length = 0, bend_radius = 0, outer_radius = 0;
        std::vector<Cut> covering{};
        std::optional<Support> support{};
        bool strain_relief = false;
    };
    struct Placement {
        std::string id;
        Joint kind;
        Point position;
        double station, copper_length, copper_grams;
    };
    struct Run {
        std::string from, to;
        double bare_od = 0, length = 0, bend_factor = 0, insulation_max_c = 0;
        std::vector<Segment> path;
        std::vector<Placement> splices;
    };
    struct Audit {
        // Smallest certified surface gaps. Empty where no such pair was tested.
        std::optional<double> clearance, thermal, emi, bend_margin, bore_margin;
        std::optional<double> stagger_margin;
        double clearance_rule = 0, thermal_rule = 0, emi_rule = 0, bend_keepout = 0, stagger = 0;
        std::map<std::string, std::vector<std::string>> violations;
    };
    struct Result {
        std::map<std::string, Run> runs;
        Audit audit;
        bool ok() const { return audit.violations.empty(); }
        std::string json() const;
    };

    // Malformed inputs throw std::invalid_argument. A failed design returns
    // diagnostics and no manufacturing data, even if earlier branches passed.
    static Result route(const Enclosure& enclosure);
};

}  // namespace kr
