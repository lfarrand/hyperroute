// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/parametric_enclosure.hpp"

#include <string_view>

namespace kr::dfm {

enum class Process { FDM, SLA, SLS, CNC, SheetMetal, Silicone, InjectionMolding };
struct Rule {
    Process process;
    double wall_mm, max_overhang_deg, min_boss_wall_od, min_boss_wall_id, draft_deg;
    double bend_per_wall, relief_per_wall, radial_clearance_mm;
};
const std::array<Rule, 7> &rules();

struct Corner {
    Vec2 xy_mm;
    double radius_mm{};
};
struct Fastener {
    std::string id;
    double hole_mm{}, screw_mm{}, head_mm{}, recess_mm{};
};
struct Boss {
    std::string id;
    double od_mm{}, id_mm{};
};
// Tool centre at the start, required travel in +X, -X, +Y, -Y order.
struct Probe {
    Vec2 xy_mm;
    std::array<double, 4> travel_mm{};
};
struct Plate {
    Vec2 min_mm, max_mm;
    std::map<std::string, std::array<Vec2, 2>> walls_and_bosses;
    std::vector<Probe> probes;
};
struct Part {
    double wall_mm{}, overhang_deg{}, draft_deg{}, bend_mm{}, relief_mm{};
    std::vector<Boss> bosses;
    std::vector<Fastener> fasteners;
    double end_mill_cutter_radius_mm{};
    std::vector<Corner> upright_pocket;
    std::optional<Plate> plate;
};

enum class Severity { Warning, Error };
struct Finding {
    Severity severity;
    std::string code, feature, remedy, unit;
    EnclosurePoint xyz_mm;
    double actual, required;
};
struct Report {
    std::vector<Finding> findings;
    bool ok() const;
    std::string json() const;
    std::string text() const;
};
Report audit(Process, const Part &);

// All boxes are min/max corners in the common PCB frame, in mm.
// The cavity is free space. Boss and obstacle boxes are occupied space.
using Boxes = std::map<std::string, EnclosureBounds>;
struct Housing {
    EnclosureBounds cavity{};
    Boxes ports, bosses, obstacles;
};
struct Revision {
    EnclosureBounds board{};
    Boxes components, connectors;
    std::map<std::string, Vec2> holes;
};
// Axis-aligned STEP datums in model coordinates. Name solids CAVITY,
// PORT:<ref>, BOSS:<ref>, BLOCK:<ref>, or map original names to these roles.
// A BREP_WITH_VOIDS with one enclosed void supplies the cavity directly.
// Also accepts named CARTESIAN_POINT pairs for measured feature bounds.
// Reject ambiguous outer shells, unsupported units and missing datums.
Housing read_step(std::string_view ascii, const std::map<std::string, std::string> &roles = {});
Report drift(const Housing &, const Revision &, double alignment_tolerance_mm = 0);
} // namespace kr::dfm
