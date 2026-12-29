// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/part_heights.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kr {

enum class ProbeMethod { ICT, FlyingProbe };
enum class ContactKind { TestPad, ThroughHole, Via, Smd };
using TestNetPair = std::pair<std::string, std::string>;

struct TestRail {
    std::string supply, return_net;
    double min_ohm = 0, nominal_v = 0, tolerance_pct = 0;
};

// Coordinates and clearances are in board micrometres (Y down). Diameter
// measures the exposed outer land. Pitch applies on each face separately.
// Limit assumptions for review: 5% R, 10% C/L/D, 0.7 V forward drop. A
// profile override takes precedence over a percentage on the footprint.
struct TestProgramProfile {
    ProbeMethod method = ProbeMethod::ICT;
    double diameter_um = 800, pitch_um = 1270, edge_um = 1000;
    double cone_half_angle_deg = 10, tip_radius_um = 100, shaft_radius_um = 600;
    double adjacency_um = 500, continuity_max_ohm = 1, isolation_min_ohm = 10;
    bool allow_smd = false;
    std::size_t channels = 4;  // Simultaneous connections, including guards.
    HeightPlan heights;
    std::map<std::string, std::vector<Box>> keepouts_um;  // F.Cu or B.Cu
    std::set<std::string> unavailable_sites;  // reference.pad or via ID
    std::set<std::string> do_not_probe;
    std::vector<TestNetPair> isolation_pairs;  // Additional net pairs.
    std::vector<TestNetPair> continuity_pairs;  // Explicit site IDs on the same net.
    std::vector<TestRail> rails;  // Only explicitly rated rails get voltage checks.
    std::set<std::string> energized_nodes;  // Every entry must be a declared supply.
    std::map<std::string, double> tolerance_pct, diode_drop_v;  // By reference.
    static TestProgramProfile flying_probe();
};

struct TestContact {
    std::string net, site, side;
    Vec2 position_um;
    double diameter_um = 0;
    ContactKind kind = ContactKind::TestPad;
    std::string rejection;  // Empty for an available contact.
    std::size_t pin = 0;    // One-based for a fixed fixture.
};

struct TestConnection {
    std::size_t contact;   // Index in ElectricalTestProgram::contacts.
    std::size_t channel;   // One-based switched channel or flying head.
};

struct ElectricalTestStep {
    std::string operation, from, to, unit;
    std::optional<double> nominal, minimum, maximum;
    std::vector<std::string> references, guard_nets;
    std::vector<TestConnection> connections;  // From, to, then one per guard.
    std::string reason;  // Nonempty means unscheduled, with no connections.
    std::string from_site, to_site;  // Required sites for continuity.
};

struct ElectricalTestProgram {
    ProbeMethod method = ProbeMethod::ICT;
    std::vector<TestContact> contacts;
    std::vector<ElectricalTestStep> steps;
    std::map<std::string, std::string> component_status;
    std::vector<std::string> inaccessible, warnings;
    std::size_t nets = 0, fixture_pins = 0;
    // Largest standard spring-pin pitch that fits each pin's nearest neighbor.
    std::size_t pins_50_mil = 0, pins_75_mil = 0, pins_100_mil = 0;
    bool dual_sided = false;
    double nodal_pct = 0, component_pct = 0;  // Component numerator includes full tests only.
    std::string json() const;
    std::string csv() const;
};

// Ideal passive coupon. A lifted site is disconnected from its net. Bridges
// join entire nets. Step indices are zero-based. No live equipment interface.
struct TestCouponFaults {
    std::set<std::string> open_sites;
    std::vector<TestNetPair> bridges;
};

struct TestReplay {
    std::vector<std::size_t> opens, shorts, unscheduled;
    bool power_blocked = false;
};

class ElectricalTestProgramGenerator {
public:
    // Requires the native board's source tree for mask and assembly metadata.
    // Invalid profiles and unknown energized nodes throw std::invalid_argument.
    static ElectricalTestProgram generate(const KiCadPcb&, const TestProgramProfile& = {});
    static TestReplay replay(const ElectricalTestProgram&, const TestCouponFaults&);
};

}  // namespace kr
