// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/router.hpp"

#include <optional>
#include <string>
#include <vector>

namespace kr {

// Board and net indices refer to the unmodified route. Each open starts from that route.
struct OpenProbe {
    std::string kind, outcome;
    std::vector<int> removed, order;
    int expansions = 0;
};

struct OpenReplacement {
    int net;
    std::vector<RoutedWire> wires;
    std::vector<RoutedVia> vias;
};

struct OpenWitness {
    int from, to;  // Board pad indices
    // Append the first path to the open net. Replace the other nets in full.
    // Their count is the first successful depth, an upper bound.
    std::vector<OpenReplacement> paths;
};

struct OpenReport {
    int net = -1, from = -1, to = -1;
    std::string classification = "inconclusive";
    std::string reason;
    std::vector<OpenProbe> probes;
    int expansions = 0, searches = 0, cycles_prevented = 0;
    std::optional<OpenWitness> witness;
};

struct OpenLimits {
    int expansions = 20000;
    int searches = 32;
};

// Route one two-pad net on a private board. Charge each expansion to the caller.
std::optional<OpenReplacement> diagnostic_path(const Board&, const RouterOptions&, int net,
                                                int& expansions, int limit);
std::vector<OpenReport> diagnose_opens(const Board&, const RouteResult&, const RouterOptions&, OpenLimits = {});
// Reject any patch that fails the independent copper and clearance checks.
std::optional<RouteResult> replay_open(const Board&, const RouteResult&, const RouterOptions&, const OpenWitness&);
std::string open_reports_json(const Board&, const std::vector<OpenReport>&, std::string (*quote)(const std::string&));

}  // namespace kr
