// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/enclosure_code_mode.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Manufacturing processes supported by the declarative Enclosure DFM matrix.
enum class EnclosureProcess {
    FDM,
    SLA,
    SLS,
    CNC,
    SheetMetal,
    Silicone,
    InjectionMolding,
};

struct EnclosureProcessRule {
    EnclosureProcess process = EnclosureProcess::FDM;
    std::string_view name;
    double min_wall_mm = 0.0;
    double max_overhang_deg = 90.0;        // From vertical; 90 disables overhang warnings.
    double min_boss_wall_ratio_od = 0.0;   // (od - id) / (2 * od)
    double min_boss_wall_ratio_id = 0.0;   // (od - id) / (2 * id)
    double min_draft_deg = 0.0;            // Zero disables draft requirement.
    double min_bend_radius_factor = 0.0;   // Minimum inner bend radius = factor * wall_mm.
    double min_bend_relief_factor = 0.0;   // Minimum relief slot = factor * wall_mm.
    double min_hole_clearance_mm = 0.0;    // Minimum radial fastener hole & head clearance.
};

const std::array<EnclosureProcessRule, 7>& enclosure_process_rules();
const EnclosureProcessRule& enclosure_process_rule(EnclosureProcess process);
std::string_view enclosure_process_name(EnclosureProcess process);

enum class EnclosureDfmSeverity { Warning, Error };

struct EnclosureDfmFinding {
    EnclosureDfmSeverity severity = EnclosureDfmSeverity::Error;
    std::string check_id;
    std::string feature;
    EnclosurePoint xyz_mm{};
    double actual = 0.0;
    double required = 0.0;
    std::string unit = "mm";
    std::string remedy;
};

struct EnclosureDfmReport {
    std::string scope; // Process name or "STEP-Drift"
    std::vector<EnclosureDfmFinding> findings;

    bool ok() const;
    std::size_t error_count() const;
    std::size_t warning_count() const;
    std::string to_json() const;
    std::string to_text() const;
};

struct EnclosureBossFeature {
    std::string id;
    double od_mm = 0.0;
    double id_mm = 0.0;
    EnclosurePoint xyz_mm{};
};

struct EnclosureFastenerFeature {
    std::string id;
    double hole_mm = 0.0;
    double screw_mm = 0.0;
    double head_mm = 0.0;
    double recess_mm = 0.0;
    EnclosurePoint xyz_mm{};
};

struct CncPocketCorner {
    EnclosurePoint xyz_mm{};
    double radius_mm = 0.0;
    std::string feature_id;
};

struct CncPlateObstacle {
    std::string id;
    Vec2 min_mm{};
    Vec2 max_mm{};
};

// Swept circular cutter probe from origin_mm along +X, -X, +Y, -Y.
struct CncRayProbe {
    std::string id;
    Vec2 origin_mm{};
    std::array<double, 4> required_travel_mm{};
};

struct CncPlateSpec {
    Vec2 min_mm{};
    Vec2 max_mm{};
    std::vector<CncPlateObstacle> obstacles;
    std::vector<CncRayProbe> probes;
};

struct EnclosureDfmSpec {
    double min_wall_mm = 0.0;
    double max_overhang_deg = 0.0;
    double draft_deg = 0.0;
    double bend_radius_mm = 0.0;
    double bend_relief_mm = 0.0;
    std::vector<EnclosureBossFeature> bosses;
    std::vector<EnclosureFastenerFeature> fasteners;
    double cnc_cutter_radius_mm = 0.0;
    std::vector<CncPocketCorner> upright_pocket_corners;
    std::optional<CncPlateSpec> cnc_plate;
};

// Evaluate all manufacturing-process DFM rules, including CNC upright internal-corner
// cutter-radius verification and 4-ray full-plate clearance checks.
EnclosureDfmReport audit_enclosure_dfm(EnclosureProcess process, const EnclosureDfmSpec& spec);

// Extract DFM features (min wall, overhang angle, mounting bosses, upright internal
// pocket corners, and full-plate CNC clearance layout) directly from a Code-Mode solid.
EnclosureDfmSpec extract_enclosure_dfm_spec(const EnclosureSolid& solid,
                                            const KiCadPcb& board,
                                            const EnclosureCodeOptions& code_options = {},
                                            double cnc_cutter_radius_mm = 1.5,
                                            double draft_deg = 0.0,
                                            double bend_radius_mm = 0.0,
                                            double bend_relief_mm = 0.0);

// Frozen external/bought STEP enclosure geometry in the common PCB coordinate frame (mm).
// cavity is free interior space; bosses and obstacles are occupied solid space.
struct StepHousingModel {
    EnclosureBounds cavity{};
    std::optional<EnclosureBounds> outer_bounds;
    std::map<std::string, EnclosureBounds> ports;
    std::map<std::string, EnclosureBounds> bosses;
    std::map<std::string, EnclosureBounds> obstacles;
};

struct PcbMechanicalSnapshot {
    EnclosureBounds board{};
    std::map<std::string, EnclosureBounds> components;
    std::map<std::string, EnclosureBounds> connectors;
    std::map<std::string, Vec2> mounting_holes;
};

struct StepDriftOptions {
    double port_alignment_tolerance_mm = 0.0;
    double boss_alignment_tolerance_mm = 0.0;
    double component_clearance_mm = 0.0;
};

// Offline ASCII ISO-10303-21 STEP parser for bought/existing enclosure housings.
// Supports BREP_WITH_VOIDS (outer + single inner cavity), MANIFOLD_SOLID_BREP,
// FACETED_BREP, CLOSED_SHELL (planar and cylindrical/curved faces), and named
// CARTESIAN_POINT datum pairs. Feature roles are CAVITY, PORT:<ref>, BOSS:<ref>,
// BLOCK:<ref>, or OBSTACLE:<ref> (directly or via role_map).
StepHousingModel parse_step_housing(std::string_view step_ascii,
                                    const std::map<std::string, std::string>& role_map = {});

// Extract current PCB outline, mounting holes, tall components, and connectors in mm.
PcbMechanicalSnapshot extract_pcb_mechanical_snapshot(const KiCadPcb& pcb,
                                                      double pcb_bottom_z_mm = 6.0);

// Audit PCB-revision drift against a frozen external STEP enclosure, reporting every
// newly introduced mechanical clash, boss offset, or port misalignment in mm.
EnclosureDfmReport audit_step_pcb_drift(const StepHousingModel& housing,
                                        const PcbMechanicalSnapshot& pcb,
                                        const StepDriftOptions& options = {});

EnclosureDfmReport audit_step_pcb_drift(const StepHousingModel& housing,
                                        const KiCadPcb& pcb,
                                        double pcb_bottom_z_mm = 6.0,
                                        const StepDriftOptions& options = {});

} // namespace kr
