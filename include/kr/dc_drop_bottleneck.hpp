// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/thermal_dc.hpp"
#include "kr/zone_fill_check.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace kr::dc_drop {

// One extracted rail. Split the copper at each junction, via tap and terminal.
// Each pour edge represents one strip of a filled sheet mesh. The width is
// the common face length. Node indices define connectivity, even in 3D.
struct Node {
    std::string id;
    Vec2 position_um;
    int layer = 0;
};

enum class Kind { Trace, Via, Pour };

struct Branch {
    std::string id;
    std::size_t from = 0, to = 0;
    Kind kind = Kind::Trace;
    double width_um = 0;  // finished width, or drill diameter for a via
    std::optional<double> plating_um = {};  // otherwise use the board material
    double clearance_um = 0;  // include the trace class floor from electrical::Report
};

// Supply all foreign copper, holes, edge segments and keepouts with their
// applicable clearance floors. Use a separate obstacle on each affected layer.
struct Obstacle {
    int layer = 0;
    Shape shape;
    double clearance_um = 0;
};

struct Network {
    ThermalDcStackup stackup;
    ThermalDcMaterials materials;
    std::vector<Node> nodes;
    std::vector<Branch> branches;
    std::vector<Obstacle> obstacles;
    bool fills_stale = false;
    std::optional<ZoneFillCheckReport> fills;  // check_zone_fills, mandatory for pours

    // The host must confirm that a width edit preserves the extracted fill
    // and topology when zones exist. It can also check project-specific rules.
    std::function<bool(const Branch&)> approve_edit;
};

struct Load {
    std::string terminal;
    std::optional<double> current_a;  // positive leaves the rail, zero is explicit
    bool assumed = false;
};

struct Case {
    std::string name;
    double supply_v = 0;
    std::vector<Load> loads;
};

struct LoadResult {
    Load load;
    double voltage_v, drop_mv;
    std::optional<std::string> bottleneck;  // largest loss on an unavoidable edge
};

// One row per branch, in network order. Positive current and drop point
// from 'from' to 'to'. Both views use the same node coordinates and layers.
struct BranchResult {
    Branch copper;
    double resistance_ohm, current_a, drop_mv, rise_c;
};

enum class Status { Solved, StaleFill, UnknownCurrent, InvalidInput, Disconnected, NumericalFailure };

struct Result {
    Status status = Status::InvalidInput;
    std::string supply, case_name;
    std::vector<std::string> unknown_loads;
    std::vector<LoadResult> loads;  // largest loss first
    std::vector<BranchResult> branches;
    std::string disclaimer = kThermalDcDisclaimer;
};

// Fixed ambient resistivity. Rise is an IPC-2152 estimate, without thermal feedback.
Result solve(const Network& network, const std::string& supply, const Case& selected);

struct Change {
    std::string terminal;
    double before_v, after_v, delta_mv;
};

struct Preview {
    Result after;
    std::vector<Change> changes;
};

// The editor owns a snapshot. Replace it on an external edit. Invalidate
// the fills immediately when the host marks its zones dirty.
class Editor {
public:
    Editor(Network network, const std::string& supply, Case selected);
    const Network& network() const { return network_; }
    const Result& result() const { return result_; }
    // A refused edit returns nullptr. The next editor action ends the preview.
    const Preview* preview(std::string trace_id, double width_um);
    bool accept();
    bool undo();
    void invalidate_fills();

private:
    struct Edit {
        std::size_t index;
        double width_um;
        Preview preview;
    };
    void exchange(Edit& edit);

    Network network_;
    Case selected_;
    Result result_;
    std::optional<Edit> pending_, undo_;
};

}  // namespace kr::dc_drop
