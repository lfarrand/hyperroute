// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/hs_channel_reach_cphy.hpp"
#include "kr/shared_return_pdn_pcie7.hpp"

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::system_match {

using pdn::Kind;
struct Block {
    std::string id;
    unsigned area;
    std::vector<std::string> allowed; // Empty permits all boards.
};
struct Net {
    std::string id, from, to; // Logical block ids.
};
struct Bridge {
    std::string id, from, to; // Board ids, undirected.
    Kind kind;
};
struct Partition {
    std::map<std::string, std::string> board;
    std::map<std::string, std::vector<std::string>> routes; // Net -> bridge ids.
    unsigned trials = 0;
    bool truncated = false;
};
// Bounded placement minimizing total bridge traversals. Empty board map
// indicates no feasible placement found within the supplied budget.
Partition partition(const std::map<std::string, unsigned>& capacities, const std::vector<Block>&,
                    const std::vector<Net>&, const std::vector<Bridge>&, unsigned trials = 10000);

enum class Gender { Plug, Socket };
struct Connector {
    std::string owner; // Board, flex or harness id. Connector keys are system-wide.
    unsigned count;
    Gender gender;
    bool pin1_left, positive_key; // Common mating view, complementary keys.
    bool terminal;                // Outer board with a launch trace instead of a through path.
    std::set<std::string> required{}; // Logical nets, independent of the physical pin order.
    bool operator==(const Connector&) const = default;
};
struct Pin {
    std::string connector;
    unsigned number;
    auto operator<=>(const Pin&) const = default;
};
using Assignments = std::map<Pin, std::string>;
// Header connector,pin,signal. Single-line fields, optional CSV quoting.
Assignments read_csv(std::string_view);

struct Connection {
    Pin a, b;
    Kind kind; // Connector = physical mate. Other kinds are internal runs.
    bool operator==(const Connection&) const = default;
};
struct System {
    std::map<std::string, Connector> connectors;
    Assignments signals;
    std::vector<Connection> connections;
    // Additional launch pins on connectors with both through and terminal paths.
    std::set<Pin> terminals{};
    // Approved cable/flex pin pairs, smaller connector name first. Without
    // a schedule only straight conductors are legal.
    std::map<Pin, Pin> conductors{};
    bool operator==(const System&) const = default;
};
enum class Fault {
    UnknownPin, Reversed, GenderMismatch, KeyMismatch, SignalMismatch, Short, Floating, Topology, Wiring
};
struct Issue {
    Fault fault;
    Pin pin; // Number zero identifies a connector-wide fault.
};
std::vector<Issue> match(const System&);

// Replace the entire pinout only if continuity and each port's net list agree.
void assign_csv(System&, std::string_view);

struct Design {
    Partition placement;
    std::vector<Net> nets;
    System system;
};
// One connector pair per used direct bridge. Cable and flex bridges use two pairs.
// Pin order follows sorted net ids. A failed placement throws.
Design synthesize(const std::map<std::string, unsigned>& capacities, const std::vector<Block>&,
                  const std::vector<Net>&, const std::vector<Bridge>&, unsigned trials = 10000);
struct Manifest {
    std::string bytes, sha256;
};
Manifest manifest(const Design&);

// One extracted model per connection in System order. Launch/receive
// sections run from source to first terminal and last terminal to load.
// Losses are positive dB at the same frequency, delays and skew in ps.
struct Channel {
    std::vector<pdn::Section> path;
    pdn::Trial trial;
    ChannelMeasurement measurement;
    // One pair per section in traversal order. An empty pin marks the driver or load.
    std::vector<std::pair<Pin, Pin>> contacts{};
};
Channel assemble(const System&, Pin from, Pin to, const std::vector<pdn::Section>& models,
                 const pdn::Section& launch, const pdn::Section& receive, double ghz, const pdn::Budget&);

// Key each model by the two physical contacts in extraction order. The
// assembler reverses section order for reverse traversal. Board runs can
// contain vias. Every model uses the same Nyquist frequency.
using Extraction = std::map<std::pair<Pin, Pin>, std::vector<pdn::Section>>;
Channel assemble_extracted(const System&, Pin from, Pin to, const Extraction&,
                           const std::vector<pdn::Section>& launch, const std::vector<pdn::Section>& receive,
                           double ghz, const pdn::Budget&);

// Item 801 passive reach. The port is immediately after port_section.
// Give explicit jitter for every section, including lossless sections.
ReachReport check_reach(const Channel&, std::string_view port_section, EyeBudget port, EyeBudget far_end,
                        double launch_jitter_ps, const std::map<std::string, double>& jitter_ps);

struct Edit {
    Pin pin;
    std::string before, after;
    bool operator==(const Edit&) const = default;
};
// Review the immutable diff, then approve it against an unchanged snapshot.
// Both commit and undo are all-or-nothing, including harness assignments.
class Proposal {
public:
    Proposal(const System&, Pin, Pin);
    const std::vector<Edit>& diff() const { return edits_; }
    bool approve(System&, const std::vector<Edit>& reviewed) const;
    bool undo(System&) const;

private:
    System before_, after_;
    std::vector<Edit> edits_;
};
} // namespace kr::system_match
