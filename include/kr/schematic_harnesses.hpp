// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/schematic_writer.hpp"

#include <compare>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

using HarnessParameters = std::map<std::string, std::string>;

struct SchematicParameterScope {
    HarnessParameters project, sheet, instance;
    // References in inherited expressions see the effective instance environment.
    std::string expand(std::string_view expression) const;
};

struct HarnessPin {
    std::string reference, number;
    unsigned index = 0;  // Must agree with the bit position, including after remapping.
    bool operator==(const HarnessPin&) const = default;
};

struct HarnessPort {
    std::string sheet, port, type;
    bool reverse = false;  // Complement every in/out direction at the receiving end.
    std::map<std::string, std::vector<HarnessPin>> pins;  // Dotted member ID, low bit first.
    bool operator==(const HarnessPort&) const = default;
};

enum class SchematicRule { NetClass, DiffPair, Clearance, MaxLength, Impedance };

struct SchematicDirective {
    SchematicRule kind;
    std::string member, value;  // For DiffPair, the positive and negative member IDs.
};

struct HarnessBinding {
    std::string instance;  // Also the default net prefix.
    HarnessPort first, second;
    SchematicParameterScope parameters = {};
    std::map<std::string, std::string> net_names = {};  // Scalar IDs or indexed IDs.
    std::vector<SchematicDirective> directives = {};
};

struct SchematicConstraint {
    SchematicRule kind;
    std::string net, value;  // Class, negative net, integer micrometres or integer ohms.
    auto operator<=>(const SchematicConstraint&) const = default;
};

struct ErcPinId {
    std::string sheet, reference, number;
    auto operator<=>(const ErcPinId&) const = default;
};

struct ErcPin {
    std::string net, electrical_type;  // Empty net means unattached.
    bool no_connect = false;
    std::string member = {}, signal_type = {};
    unsigned width = 1;
    bool operator==(const ErcPin&) const = default;
};

using ErcPins = std::map<ErcPinId, ErcPin>;

struct HarnessConnection {
    std::string instance, member, net;
    ErcPinId first, second;
    bool operator==(const HarnessConnection&) const = default;
};

struct HarnessExpansion {
    std::vector<HarnessConnection> members;
    std::vector<SchematicNetEntry> nets;
    std::vector<SchematicConstraint> constraints;
    ErcPins pins;
};

// Compile a version 1 kr_harness.json dictionary. Invalid schemas or bindings
// throw std::invalid_argument before any expansion is handed to a writer.
class SignalHarnessResolver {
public:
    explicit SignalHarnessResolver(std::string_view json);
    HarnessExpansion resolve(const std::vector<HarnessBinding>& bindings) const;

private:
    struct Member {
        std::string name, direction, electrical_type, pair, net_class;
        unsigned width;
    };
    using Contract = std::map<std::string, Member>;
    std::map<std::string, Contract> types_;
};

enum class LiveErcIssue {
    OutputConflict, UndrivenInput, FloatingPower, HarnessMismatch, UnconnectedPin
};

struct LiveErcFinding {
    LiveErcIssue issue;
    ErcPinId pin;
    std::string net, member;
    auto operator<=>(const LiveErcFinding&) const = default;
};

class IncrementalLiveErc {
public:
    using Findings = std::set<LiveErcFinding>;
    using Delta = std::map<ErcPinId, std::optional<ErcPin>>;  // nullopt deletes a pin.
    explicit IncrementalLiveErc(const ErcPins& pins);
    // The extractor stores connectivity. The editor supplies explicit no-connect flags.
    static ErcPins from_netlist(const ExtractedSchematicNetlist& netlist,
                                const std::set<ErcPinId>& no_connects = {});
    static Findings batch(const ErcPins& pins);
    const Findings& apply(const Delta& changes);
    const Findings& findings() const { return findings_; }
    const auto& checked_nets() const { return checked_nets_; }
    const auto& checked_sheets() const { return checked_sheets_; }

private:
    ErcPins pins_;
    std::map<std::string, ErcPins> nets_;
    std::map<std::string, Findings> by_net_;
    Findings findings_;
    std::set<std::string> checked_nets_, checked_sheets_;
};

struct VariantSchematic {
    SchematicSheetSpec sheet;  // Projected copy, including effective fields.
    schematic::Sheet overlay;  // Sheet coordinates in mm, usable directly by a view.
    std::string svg, pdf;      // Transparent overlay pages.
};

class VariantSchematicRenderer {
public:
    // sheet_path is the parent UUID path without the trailing slash (empty at root).
    static VariantSchematic render(const SchematicSheetSpec& base,
                                   const AssemblyVariantReport& assembly,
                                   std::string_view sheet_path = {},
                                   double width_mm = 297, double height_mm = 210);
};

}  // namespace kr
