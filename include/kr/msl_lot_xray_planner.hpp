// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/msl_reflow_audit.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

// All timestamps use seconds on one clock. Supply the qualified limits separately.
struct ReelBake {
    std::int64_t start_s = 0, end_s = 0;
    int temperature_c = 0;
    bool validated = false;
};

struct MslReel {
    std::string reel_id, part_id;
    Msl msl_level = Msl::Unknown;
    int qty_available = 0;
    double floor_life_hours = 0;
    std::optional<std::int64_t> opened_at = {}; // A sealed reel opens at first setup.
    double accumulated_exposure_hours = 0; // Before this opening.
    std::optional<ReelBake> validated_bake_state = {};
    bool bake_banned = false;
    int min_bake_c = 0, max_bake_c = 0;
    std::int64_t min_bake_s = 0;
};

// Each draw needs one physical reel. Use separate draws for a split lot.
struct ReelDemand {
    std::string part_id;
    int quantity = 0;
};

struct MslLot {
    std::string lot_id;
    std::vector<ReelDemand> demand;
    std::int64_t due_s = 0, queue_s = 0, process_s = 0;
    std::vector<std::string> process_steps = {}; // Additional steps before reflow.
    std::optional<std::set<std::string>> allowed_steps = {};
};

struct MslShift {
    std::vector<MslReel> reels;
    std::vector<MslLot> lots;
    std::size_t feeder_slots = 0;
    std::int64_t start_s = 0, reload_s = 0;
};

struct ReelDraw {
    std::string reel_id;
    int quantity = 0, remaining = 0;
    std::int64_t opened_at = 0;
    double exposure_hours = 0; // At reflow.
    bool operator==(const ReelDraw&) const = default;
};

struct LotRun {
    std::string lot_id;
    std::int64_t start_s = 0, queue_start_s = 0, reflow_s = 0;
    std::set<std::string> mounted, loads;
    std::vector<ReelDraw> draws; // In demand order.
    bool operator==(const LotRun&) const = default;
};

struct MslSchedule {
    std::vector<LotRun> runs;
    std::size_t feeder_changes = 0; // Count each load, including initial setup.
    bool operator==(const MslSchedule&) const = default;
};

struct MslLotPlan {
    std::optional<MslSchedule> due_order, selected; // No value means infeasible.
    bool operator==(const MslLotPlan&) const = default;
};

class MslLotPlanner {
public:
    // Malformed input throws std::invalid_argument. Keep due order on a tie.
    static MslLotPlan plan(const MslShift& shift);
    static bool verify(const MslShift& shift, const MslSchedule& schedule);
};

enum class XrayDefect { Void, HeadInPillow, Bridge, OpenNonWet, InsufficientSolder };

struct XrayPair {
    XrayDefect first = XrayDefect::Void, second = XrayDefect::Void; // In enum order.
    auto operator<=>(const XrayPair&) const = default;
};

struct XrayAngle {
    int tilt_mdeg = 0, azimuth_mdeg = 0;
    auto operator<=>(const XrayAngle&) const = default;
};

// Lower bounds from reference images at this angle. Overlaps are upper bounds
// on the fraction of the distinguishing signal that each obstruction can hide.
struct XrayMeasurement {
    int gap_um = 0, contrast_counts = 0;
    int neighbor_permille = -1, opposite_permille = -1;
};

// A negative bound means missing evidence. Declare zero explicitly.
struct XrayCalibration {
    bool calibrated = false;
    int attenuation_permille = -1; // Upper bound on beam loss.
    int focal_spot_um = 0, source_object_mm = 0, object_detector_mm = 0;
    int pose_error_um = -1, tilt_slope_ppm = -1, lever_um = -1;
    int resolution_um = 0, noise_counts = -1;
    std::map<XrayPair, XrayMeasurement> measurements;
};

struct XrayRecipe {
    std::string package;
    std::set<XrayPair> pairs;
    std::map<XrayAngle, XrayCalibration> views;
};

struct XrayPlan {
    std::map<XrayAngle, std::set<XrayPair>> observable;
    std::set<XrayAngle> selected;
    std::set<XrayPair> resolved, unresolved;
    bool operator==(const XrayPlan&) const = default;
};

class XrayViewPlanner {
public:
    static XrayPlan plan(const XrayRecipe& recipe);
    // Check the evidence and coverage of any proposed subset.
    static bool verify(const XrayRecipe& recipe, const XrayPlan& plan);
};

} // namespace kr
