// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/current_sizing.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace kr::electrical {

// Key by kind and KiCad UUID. Keep the binding separately so a change to it
// cannot turn a stale tag into a lookup miss followed by a silent default.
struct Object {
    std::string key;
    std::string net;
    std::string layer;
    std::string binding;  // pin reference and number, or unordered trace endpoints
    bool operator==(const Object&) const = default;
};

Object identify(const KiCadPad& pin, std::string layer);
Object identify(const KiCadSegment& trace);

struct Quantity {
    double value = 0;
    std::string unit;
};

struct Power {
    Quantity load;       // A or mA
    Quantity copper;     // finished thickness in um or weight in oz/ft2
    double rise_c = kDefaultDeltaTC;
};

struct Signal {
    Quantity frequency;  // Hz, kHz, MHz or GHz
    Quantity edge;       // ps or ns
};

enum class Rating { Unknown, Operating, AbsoluteMaximum };
struct Datasheet {
    std::string source;
    std::string citation;
    std::string conditions;
    Rating rating = Rating::Unknown;
};

struct Setting {
    std::string name;
    std::variant<Power, Signal> values;
    std::optional<double> clearance_um;
    std::optional<Datasheet> datasheet;
    bool confirmed = false;

    // Replacing the evidence invalidates any earlier confirmation.
    void propose(Datasheet evidence);
};

struct Tag {
    Object object;
    Setting setting;
};
using Tags = std::map<std::string, Tag>;           // Object::key
using Defaults = std::map<std::string, Setting>;  // exact net name

struct Floors {
    double min_clearance_um = 0;
    double min_current_a = 0;
    double min_width_um = 0;
    double max_rise_c = kDefaultDeltaTC;
};

enum class Issue {
    MissingOrDuplicate, NetChanged, BindingChanged, Unconfirmed, InvalidSource,
    AbsoluteMaximum, InvalidClass, InvalidQuantity, MissingCopper, CopperConflict,
    InvalidFloors, ClearanceFloor, CurrentFloor, ThermalFloor, SizingUnresolved
};
enum class Rule { DcWidth, DcCurrent, Length, BendAngle, Impedance, ReturnPath };
enum class Status { Applied, Failed, Unsupported };
enum class Origin { ObjectTag, NetDefault };

struct AppliedRule {
    Object object;
    Origin origin;
    Rule rule;
    Status status;
};

struct SignalTarget {
    Object object;
    std::string class_name;
    double frequency_hz;
    double edge_ps;
    double knee_hz;  // EMC convention, 0.5 / edge time
};

// Consumers receive only this object. A missing handler or a declined
// request is unsupported. No whole-net routing or repair is implicit.
using SignalHandlers = std::map<Rule, std::function<Status(const SignalTarget&)>>;

struct Report {
    std::vector<Issue> issues;
    std::vector<AppliedRule> rules;
    double clearance_um = 0;
    std::optional<TraceSizingResult> sizing;
    std::optional<double> required_width_um;
    std::optional<double> capacity_a;
};

// To audit stale tags, pass each saved Tag::object, including missing UUIDs.
// To check an untagged selection, pass its current identity.
Report evaluate(const KiCadPcb& pcb, const Object& selection, const Tags& tags,
                const Defaults& defaults = {}, const Floors& floors = {},
                const SignalHandlers& handlers = {});

// Local sidecar only. Invalid or incomplete data throws before publication.
void save(const std::filesystem::path& path, const Tags& tags);
Tags load(const std::filesystem::path& path);

}  // namespace kr::electrical
