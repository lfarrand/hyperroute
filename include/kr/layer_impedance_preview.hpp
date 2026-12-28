// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dru_rules.hpp"
#include "kr/object_electrical_class.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::impedance {

// Use the engine compiled for this board and project, including the active fab policy.
struct Context {
    const KiCadPcb& pcb;
    const KiCadDesignRules& project;
    const DruRuleEngine& dru;
    const electrical::Defaults& classes;
    bool stackup_confirmed = false;
    electrical::Floors safety;
};

enum class Unit { Ohms, Percent };
struct Target {
    double ohms = 0;
    double tolerance = 0;
    Unit unit = Unit::Ohms;
    std::optional<double> gap_um;  // Fixed edge gap for two nets. Absent for single traces.
    bool operator==(const Target&) const = default;
};

struct Selection {
    std::string class_name;
    std::set<std::string> nets;  // Exact members to edit, even when other nets share the class.
};

struct Layer {
    std::string name;
    std::string reference_net;  // Required on each adjacent reference layer.
    Target target;
    double step_um = 0;
    Vec2 start_um, end_um;  // Cursor span, centered between the legs for a pair.
};

enum class Status {
    InvalidInput, UnconfirmedStackup, IncompleteStackup, MissingReference,
    PlaneGap, RuleConflict, OffGrid, Unsolvable, OutsideTolerance, UnknownCoupling, Pass
};

struct Reading {
    Status status = Status::InvalidInput;
    double width_um = 0;
    std::optional<double> gap_um;
    std::optional<double> ohms;
    bool operator==(const Reading&) const = default;
};

struct Deviation {
    std::string net, uuid;
    Reading measured;
};

struct Preview {
    std::string layer;
    Reading cursor;
    std::vector<Deviation> deviations;
};

// Check the cursor and independently audit existing copper on this layer.
// A missing or ambiguous mate cannot give a differential pass.
Preview preview(const Context& context, const Selection& selection, const Layer& layer);

struct Rule {
    std::string class_name, reference_net;
    Target target;
    double width_um = 0;
    bool operator==(const Rule&) const = default;
};

// These overrides supply dimensions only. Project limits and object tags stay intact.
class Rules {
public:
    using Key = std::pair<std::string, std::string>;  // exact net, signal layer
    using Table = std::map<Key, Rule>;
    const Table& entries() const { return rules_; }

    // Recalculate all approved layers before publication. Failure preserves Undo.
    bool apply(const Context& context, const Selection& selection, const std::vector<Layer>& approved);
    bool undo();

private:
    Table rules_;
    std::optional<Table> previous_;
};

}  // namespace kr::impedance
