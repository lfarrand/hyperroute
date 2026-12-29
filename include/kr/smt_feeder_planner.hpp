// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <compare>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace kr {

enum class SmtSide { Top, Bottom };

struct SmtLine {
    std::string mpn, package;
    int tape_width_mm = 8;  // Zero selects a JEDEC tray.
    auto operator<=>(const SmtLine&) const = default;
};

struct SmtPart {
    std::string reference;
    SmtLine line;
    std::string nozzle_class;
    Vec2 board_mm;
    double rotation_deg = 0, height_mm = 0;
    SmtSide side = SmtSide::Top;
    bool dnp = false;
    double tape_pitch_mm = 4;
    double lead_pitch_mm = 0;  // Required for BGA and QFP packages.
    std::vector<Vec2> local_fiducials_mm = {};
};

struct SmtPanel {
    Vec2 offset_mm;
    int quarter_turns = 0;  // Counterclockwise, board Y down, then translate.
};

struct SmtReservation {
    int slot = 0;  // All slot, head and panel indices are zero-based.
    SmtLine line;  // A fixed feeder occupies slots even if unused.
};

struct SmtFeederBank {
    std::string name;
    int slot_count = 0;
    double slot_pitch_mm = 0;
    Vec2 origin_mm;  // Pickup at slot zero, slots run along +X.
    std::vector<int> blocked_slots = {};
    std::vector<SmtReservation> fixed = {};
};

struct SmtMachine {
    int gantry_heads = 2;
    double head_spacing_mm = 16, clearance_radius_mm = 5;
    Box reach_mm;  // Common calibrated pickup and placement envelope for all heads.
    std::map<std::string, int> nozzles;  // Simultaneously available tips by class.
    std::vector<SmtFeederBank> feeder_banks;
    std::map<std::string, Vec2> tray_zones;  // One indexed tray per fixed pickup port.
    double travel_mm_s = 500, pick_s = 0.08, place_s = 0.1, change_s = 1;
};

struct SmtJob {
    SmtMachine machine;
    std::vector<SmtPart> parts;  // Complete SMT population, including any DNP rows.
    std::vector<SmtPanel> panels = {SmtPanel{}};
    std::map<SmtSide, std::vector<Vec2>> global_fiducials_mm;
};

struct SmtStation {
    SmtLine line;
    std::string bank;
    int slot = 0, width = 0;  // Trays have slot and width zero.
    Vec2 pickup_mm;
};

struct SmtStep {
    std::size_t cycle = 0, panel = 0;
    int head = 0;
    std::string reference;
    SmtSide side = SmtSide::Top;
    SmtLine line;
    Vec2 board_mm, panel_mm;
    double rotation_deg = 0;
};

struct SmtProgram {
    std::vector<SmtStation> feeders;
    std::vector<SmtStep> steps;  // One simultaneous pickup per cycle, in place order.
};

struct SmtAudit {
    std::vector<std::string> errors, warnings;
    std::size_t expected = 0, placed = 0, cycles = 0, gang_picks = 0, nozzle_changes = 0;
    double travel_mm = 0, naive_travel_mm = 0, travel_savings_pct = 0;
    double seconds_per_board = 0, naive_seconds_per_board = 0, cph = 0;
    bool verified() const { return errors.empty(); }
};

struct SmtPlan {
    SmtProgram program;
    SmtAudit audit;
};

class SmtFeederSequencePlanner {
public:
    static SmtPlan plan(const SmtJob& job);
    static SmtAudit verify(const SmtJob& job, const SmtProgram& program);
    // Both exports replay first. An invalid program throws std::invalid_argument.
    static std::string json(const SmtJob& job, const SmtProgram& program);
    static std::string csv(const SmtJob& job, const SmtProgram& program);
};

}  // namespace kr
