// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/protocol_compliance.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace kr {
struct RoutedPairLeg;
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
std::vector<Bounce> shared_return(const Network&, const std::vector<Return>&);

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
// Trapezoidal integration. Align ramp corners to the grid and halve step_s
// to check convergence. Invalid or floating circuits throw invalid_argument.
Droop transient(const Network&, const std::vector<Port>&, double step_s, std::size_t steps);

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
Status assess(Link, const Model& package, const Model& channel, const ChannelMeasurement& route);

} // namespace kr::pdn
