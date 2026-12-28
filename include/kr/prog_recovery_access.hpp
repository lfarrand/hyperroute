// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"
#include "kr/test_access_audit.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace kr {

// All dimensions are in um. A straight approach sweeps a cylinder from the
// stated height above the board to infinity. Negative dimensions mean unknown.
struct ProgSweep {
    int radius_um = -1;
    int tip_um = -1;
};

struct ProgPin {
    std::string device_pin, net;
};

struct ProgControl {
    std::string name;  // Designer's action, e.g. "hold reset".
    ProgPin target;
    std::string side, reference, pin;
    bool button = false;  // Fitted actuator at footprint origin, otherwise an exposed pad.
    ProgSweep sweep;
};

// Fixture coordinates are as seen from the approach face (+Y down). The
// first two named round NPTHs define the origin and direction. No scaling.
// Hole IDs are reference.pad, including the trailing dot for unnumbered pads.
struct ProgHole {
    std::string id;
    Vec2 at_um;
    int peg_radius_um = -1;
};

struct ProgEnvelope {
    std::string name;
    Vec2 at_um;
    ProgSweep sweep;
};

struct ProgFixture {
    std::vector<ProgHole> holes;
    std::map<std::string, Vec2> contacts_um;
    std::vector<ProgEnvelope> envelopes;  // Body and latches in the same pose.
};

struct ProgConnector {
    std::string reference;
    std::map<std::string, std::string> pins;  // Contact name -> connector pad number.
    ProgSweep plug;  // Centered on the footprint origin.
};

struct ProgUnused {};
enum class ProgState { Unknown, BareBoard, Cased };

struct ProgMethod {
    std::variant<std::monostate, ProgUnused, ProgFixture, ProgConnector> access;
    ProgState state = ProgState::Unknown;
    std::string side, pin_map_source;
    int tolerance_um = -1;  // Maximum registration error and extra clearance.
    // Independent requirements include every return and reference contact.
    std::map<std::string, ProgPin> required;
    // An explicit empty list means no simultaneous boot/reset controls.
    std::optional<std::vector<ProgControl>> controls;
};

struct ProgDevice {
    ProgMethod first_load, update, recovery;
};

struct ProgZone {
    std::string side, name;
    Box box_um;  // KiCad board coordinates, Y down.
};

struct ProgVariant {
    std::map<std::string, ProgDevice> devices;  // Effective fitted reference.
    std::vector<ProgZone> keepouts;  // Full-height forbidden regions.
    std::optional<std::vector<ProgZone>> openings;  // Absent = unknown case.
};

struct ProgAccessPlan {
    std::map<std::string, ProgVariant> variants;  // Empty key selects the base assembly.
    std::string project_json = "{}";
    TestFixtureProfile profile = default_test_fixture_profile();
    std::set<std::string> do_not_probe;
    HeightPlan heights;
};

enum class ProgStatus { Pass, Fail, Incomplete, DeclaredUnused };

struct ProgResult {
    std::string variant, device, method, pin_map_source;
    ProgStatus status;
    std::string reason;
};

using ProgAccessReport = std::vector<ProgResult>;

// Read-only physical access check. It cannot establish firmware behavior.
// Incomplete means unassessed (missing data or unsupported access).
ProgAccessReport audit_prog_recovery_access(const KiCadPcb& pcb, const ProgAccessPlan& plan);
std::string format_prog_recovery_access_json(const ProgAccessReport& report);
std::string format_prog_recovery_access_text(const ProgAccessReport& report);

}  // namespace kr
