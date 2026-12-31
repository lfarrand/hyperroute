// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/test_program_gen.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

// Use board coordinates in micrometres. Rotate about the origin before translation.
// The tolerance gives the half width on each board axis. Give zero explicitly.
struct ToolRegistration {
    std::set<int> degrees;
    std::optional<Vec2> tolerance_um;
};

struct ToolSetup {
    int degrees = 0;
    Vec2 offset_um;
};

enum class ReuseFailure {
    None, MissingData, Mapping, Fiducial, Coverage, ForbiddenPaste, Contact,
    Stroke, PlateCollision, ProbeCollision, Channel, LostCheck
};

struct ToolDecision {
    ReuseFailure failure = ReuseFailure::MissingData;
    std::optional<ToolSetup> setup; // The valid setup or the setup that failed.
    Vec2 error_um;                 // Add this error to the setup offset for the witness.
    double gap_error_um = 0;
    std::string subject;           // Site, fiducial, obstacle, part or operation.
    std::optional<std::size_t> aperture, check; // Zero-based indices.
    std::size_t pin = 0, actual_pin = 0, expected_channel = 0, actual_channel = 0; // One-based.
    bool reusable() const { return failure == ReuseFailure::None; }
};

// Give one face per foil. Use exact rectangular openings and copper lands.
struct FoilAperture {
    std::string site, net;
    Box bounds_um;
    double min_overlap = 0; // Fraction of this opening that must print on the land.
};

struct ExistingFoil {
    std::string side; // F.Cu or B.Cu.
    ToolRegistration registration;
    std::vector<Vec2> offsets_um; // All permitted machine settings, in preference order.
    double thickness_um = 0;
    std::map<std::string, Vec2> fiducials_um;
    std::optional<Vec2> fiducial_limit_um;
    std::vector<FoilAperture> apertures;
};

enum class PasteUse { Unknown, Required, NoPaste, Unfitted };

struct ReplayLand {
    std::string net;
    Box copper_um;
    PasteUse paste = PasteUse::Unknown;
};

struct RevisedPasteFace {
    std::string side;
    std::map<std::string, Vec2> fiducials_um;
    std::map<std::string, ReplayLand> lands; // Key by unique site ID. Include unprinted pads.
    std::map<std::string, Box> keepouts_um;
};

struct FixedProbe {
    double tip_radius_um = 0, body_radius_um = 0;
    double free_reach_um = 0; // Distance from the plate to the free tip.
    std::optional<double> min_stroke_um, max_stroke_um;
};

struct DrilledPlate {
    ToolRegistration registration;
    std::optional<Vec2> offset_um;
    double gap_um = 0; // Nominal distance from the plate to the board surface.
    std::optional<double> z_tolerance_um;
    ElectricalTestProgram original; // Pin positions, wiring and checks.
    std::map<std::size_t, FixedProbe> probes; // Key by the original pin number.
};

struct FixturePart {
    std::string reference, side;
    Box bounds_um;
    std::optional<double> height_um;
};

struct RevisedFixture {
    ElectricalTestProgram program;
    // Give a solid exposed disc at each revised contact. Exclude holes and mask.
    std::map<std::string, double> exposed_radius_um;
    std::optional<std::vector<FixturePart>> parts; // Give an empty list for a bare board.
};

ToolDecision replay_foil(const ExistingFoil&, const RevisedPasteFace&);
ToolDecision replay_fixture(const DrilledPlate&, const RevisedFixture&);

} // namespace kr
