// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kr {
struct PartThermalElectricalRecord;
}

namespace kr::pin_audit {

enum class Verdict { Unassessed, Fault, Pass };

struct Check {
    Verdict verdict = Verdict::Unassessed;
    std::string code, evidence;
    bool operator==(const Check&) const = default;
};

enum class Family { Unknown, PinHeader, ShroudedKeyed, FpcFfc, UsbC };
enum class Orientation { Straight, HalfTurn, MirrorX, MirrorY };
enum class Role { Unknown, Ground, Supply, Tx, Rx, DPlus, DMinus, CanH, CanL };

struct Point {
    int x_um = 0, y_um = 0;
    bool operator==(const Point&) const = default;
};

struct Box {
    Point low, high;
};

// Use the same axes for both faces in the straight pose.
// Each box covers the full insertion stroke. Include all clearance in the boxes.
struct Geometry {
    Box body;
    std::vector<Box> walls, tabs, slots;
    std::vector<Orientation> possible;
};

struct Contact {
    std::string pin;
    std::optional<Point> centre;
    Role role = Role::Unknown;
};

struct Face {
    std::string ref;
    Family family = Family::Unknown;
    // Use the same interface ID for parts that can engage each other.
    std::string interface_id;
    std::optional<int> pitch_um;
    std::optional<Geometry> geometry;
    std::vector<Contact> contacts;
};

struct Pose {
    std::string socket;
    Orientation orientation = Orientation::Straight;
    Point shift;
    std::vector<std::pair<std::string, std::string>> pairs;
    bool operator==(const Pose&) const = default;
};

struct MatingAudit {
    std::vector<Pose> reachable;
    std::vector<Check> checks;
    bool operator==(const MatingAudit&) const = default;
};

// Only the specified orientations at zero offset on the intended socket are correct.
MatingAudit audit_mating(const Face& plug, const std::vector<Face>& sockets, const std::string& intended,
                         const std::vector<Orientation>& correct);

// A positive reach makes a contact close earlier and open later.
// Measure each reach from the same plane. Tolerances are local to each contact.
struct Travel {
    std::string pin;
    std::optional<int> make_um, release_um, tolerance_um;
};

struct Tilt {
    // Use one tangent for the entire row. Supply the two limits in parts per million.
    std::optional<int> datum_x_um, min_tan_ppm, max_tan_ppm;
};

std::vector<Check> audit_order(const Face& plug, const std::vector<Travel>& travel, Tilt tilt);

// The first two pins form one fixed pair. The last two form the other pair.
Check audit_switch(const std::string& ref, const std::array<std::string, 4>& pins, const std::string& trace_a,
                   const std::string& trace_b);

enum class Device { Unknown, NMos, PMos, Npn, Pnp, Diode };
enum class Terminal { Unknown, Gate, Drain, Source, Base, Collector, Emitter, Anode, Cathode };

struct Lead {
    std::string pin;
    Terminal physical = Terminal::Unknown;
    Terminal wired_as = Terminal::Unknown;
    std::optional<int> off_mv;
};

// Supply the physical pin map from the package drawing. Use the circuit role for wired_as.
// The forward voltage applies to the body diode or to the discrete diode.
std::vector<Check> audit_device(const std::string& ref, Device device, const std::vector<Lead>& leads,
                                std::optional<int> forward_mv);

Check audit_bias(const std::string& ref, const PartThermalElectricalRecord& part, double bias_v, double minimum_f);

struct Crystal {
    std::string ref;
    // Supply all five values in femtofarads. Zero stray capacitance needs an explicit zero.
    std::optional<int> c1, c2, stray, target, tolerance;
};

Check audit_crystal(const Crystal& load);

}  // namespace kr::pin_audit
