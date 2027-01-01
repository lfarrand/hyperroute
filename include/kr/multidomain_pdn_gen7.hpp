// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/protocol_compliance.hpp"

#include <complex>
#include <cstddef>
#include <functional>
#include <span>
#include <map>
#include <string>
#include <vector>

namespace kr {
struct RoutedPairLeg;
struct DcNetSolveResult;
namespace dc_drop {
struct Network;
}
}

namespace kr::pdn {

// Node 0 is the ideal incremental reference. Number remaining nodes 1..nodes.
// A branch is a series connection. Zero L or C omits that element.
struct Branch {
    std::size_t a, b;
    double ohm, henry = 0, farad = 0;
};
struct Network {
    std::size_t nodes;
    std::vector<Branch> branches;
};
struct Return {
    std::string rail;
    std::size_t node;
    double amps;
};
struct Bounce {
    std::string rail;
    double total_mv = 0;
    std::map<std::string, double> contribution_mv; // Includes self.
};
// At DC, open series capacitors and short inductors. Each DC path
// must have positive resistance. Include zero-current observation taps.
std::vector<Bounce> shared_return(const Network&, const std::vector<Return>&);

// Use node indices from the extracted copper, including the reference.
// Each balanced thermal solution supplies one rail at one return tap.
Return thermal_return(const DcNetSolveResult& rail, std::size_t tap);
std::vector<Bounce> extracted_return(const dc_drop::Network&, std::size_t reference,
                                     std::vector<Return> loads);

// Small signal about the unloaded VRM. Use separate branches to node 0 for
// the regulator output and ground. Each current ramps linearly then holds.
struct Port {
    std::string group;
    std::size_t supply, ground;
    double amps, rise_s, start_s = 0;
};
struct Peak {
    std::string group;
    double mv = 0, time_s = 0;
};
struct Droop {
    std::vector<Peak> ports;
    Peak worst;
};
// Z[observer][driver] in ohms. Only the group and terminals of each port
// enter this small-signal solve. Use positive frequencies.
using ImpedanceMatrix = std::vector<std::vector<std::complex<double>>>;
ImpedanceMatrix port_impedance(const Network&, const std::vector<Port>&, double hz);

struct Sample {
    double droop_mv, ground_mv;
};
// The observer receives one row in port order at each step after t=0.
// Copy samples before the callback returns.
using Observer = std::function<void(double time_s, std::span<const Sample>)>;
// Trapezoidal integration. Align ramp corners to the grid and halve step_s
// to check convergence. Invalid or floating circuits throw invalid_argument.
Droop transient(const Network&, const std::vector<Port>&, double step_s, std::size_t steps,
                const Observer& observe = {});

enum class Kind { Trace, Via, Connector, Cable, Flex };
struct Budget {
    double loss_db, delay_ps, skew_ps, impedance_ohm, tolerance_ohm;
};
struct Section {
    std::string id;
    Kind kind;
    double loss_db, delay_ps, signed_skew_ps, impedance_ohm;
};
struct Overrun {
    std::string id, metric; // Empty id is the end-to-end budget.
    double actual, limit, excess;
};
struct Trial {
    double loss_db = 0, delay_ps = 0, signed_skew_ps = 0;
    double min_ohm = 0, max_ohm = 0;
    std::vector<Overrun> overruns;
};
// Routed measurements at one frequency, keyed by segment or via UUID.
// Optional local allocations supplement the end-to-end limits.
Trial compare(const Budget&, const std::vector<Section>&, const std::map<std::string, Budget>& allocations = {});

// Use inspect_routed_diff_pair output with a model for every routed UUID.
// Trace loss, delay and signed skew are per mm. Via values are per transition.
// Rejoin split segments and arc chords before testing their allocations.
Trial compare_route(const Budget&, const RoutedPairLeg&, std::vector<Section> models,
                    const std::map<std::string, Budget>& allocations = {});

// Supply one budget per planned section in source-to-load order.
// Leave to_layer empty for a trace. Bind each slot to its actual UUID
// through models in the same planned order. Use extracted model values.
struct PlannedSection {
    std::string layer, to_layer;
    Budget budget;
};
struct LayoutTrial {
    Trial electrical;
    std::vector<Section> measured; // Per UUID after length scaling, in planned order.
    std::vector<std::string> routed_order;
    std::vector<std::string> layer_changes; // UUIDs with a different layer or via span.
    bool order_changed = false;
};
LayoutTrial compare_layout(const Budget&, const std::vector<PlannedSection>&, const RoutedPairLeg&,
                           std::vector<Section> models);

enum class Link { Pcie7, Cei224G, Ddr5Cudimm };
enum class Status { Unassessed, Pass, Fail };
struct Profile {
    Link link;
    unsigned revision;
    std::string name, modulation;
    double gt_s;
    ChannelMask mask;
};
// Versioned engineering allocations, not normative certification limits.
const Profile& profile(Link);
// Sdd21 and Sdd11 loss magnitudes extracted at each mask knot. For the
// single-ended CUDIMM DQ screen use S21 and S11. Package covers both ends.
struct Model {
    std::string id;
    std::vector<ChannelPoint> samples;
};
// Supply distinct model identifiers. A missing or incomplete model takes
// precedence over any other result. Use the item 652 report exporters.
ProtocolComplianceReport assess_report(Link, const Model& package, const Model& channel,
                                       const ChannelMeasurement& route);
Status assess(Link, const Model& package, const Model& channel, const ChannelMeasurement& route);

} // namespace kr::pdn
