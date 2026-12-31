// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/xsignal.hpp"
#include <compare>
#include <map>
#include <set>
#include <variant>

namespace kr {

enum class CSetKind { ECSet, PCSet, SCSet };
enum class CSetField {
    MinDelayPs,
    MaxDelayPs,
    RelativeDelayPs,
    StaticPhasePs,
    StaticPhaseUm,
    DynamicPhasePs,
    DynamicPhaseUm,
    WindowUm,
    Topology,
    MinWidthUm,
    PreferredWidthUm,
    MaxWidthUm,
    ViaList,
    DiffWidthUm,
    DiffGapUm,
    NeckWidthUm,
    NeckGapUm,
    MaxNeckUm,
    LineUm,
    PadUm,
    ViaUm,
    ShapeUm
};
using CSetValue = std::variant<double, std::string, std::vector<std::string>>;
using CSetFields = std::map<CSetField, CSetValue>;
struct CSetTemplate {
    CSetKind kind;
    std::string parent;
    CSetFields fields;
};
enum class CSetScope { NetClass, Bus, DiffPair, XNet };
struct CSetTarget {
    CSetScope scope;
    std::string name;
    CSetKind kind;
    auto operator<=>(const CSetTarget&) const = default;
};
struct CSetCell {
    CSetValue effective;
    std::optional<CSetValue> baseline;
    std::string source; // Defining ancestor of baseline. Empty if introduced locally.
    bool overridden = false;
    bool differs() const { return !baseline || effective != *baseline; }
};
using CSetView = std::map<CSetField, CSetCell>;

// Each successful edit records one transaction. Invalid edits throw invalid_argument
// before publication, including edits to an ancestor that invalidate a descendant.
class CSetLibrary {
  public:
    CSetLibrary(double fabrication_width_um, double fabrication_clearance_um,
                std::map<CSetField, double> additional_floors = {});
    void define(std::string name, CSetTemplate definition);
    void attach(CSetTarget target, std::string name, CSetFields overrides = {});
    void override_fields(const CSetTarget& target, const CSetFields& patch);
    void reset(const CSetTarget& target, std::optional<CSetField> field = {});
    CSetView resolve(const CSetTarget& target) const;
    CSetView diff(const CSetTarget& target) const;
    bool undo();
    bool redo();

  private:
    struct Binding {
        std::string name;
        CSetFields local;
    };
    struct State {
        std::map<std::string, CSetTemplate> templates;
        std::map<CSetTarget, Binding> bindings;
    };
    std::map<CSetField, double> floors_;
    State live_;
    std::vector<State> past_, future_;
    CSetView evaluate(const State&, CSetKind, const Binding&) const;
    void publish(State next);
};

enum class PassiveKind {
    SeriesResistor,
    AcCapacitor,
    ResistorPack,
    CommonModeChoke,
    Ferrite,
    Unknown,
    Active
};
struct PassiveChannel {
    std::string a, b;
    std::optional<double> delay_ps = {};
};
struct PassiveApproval {
    std::string ref, library_id, value;
    PassiveKind kind;
    std::vector<PassiveChannel> channels;
};
struct PassiveXNet {
    std::vector<std::string> nets; // Ordered from the lexically first terminal.
    std::vector<XSignalSeriesComponentSpec> hops;
    bool operator==(const PassiveXNet&) const = default;
};
struct PassiveDiscovery {
    std::vector<PassiveXNet> paths;
    std::map<std::string, std::string> refused;
    bool operator==(const PassiveDiscovery&) const = default;
};
// Approval is bound to the exact populated instance, footprint and value. A bad
// channel rejects its entire table. Branched/cyclic components have no series path.
PassiveDiscovery discover_passive_xnets(const KiCadPcb&, const std::vector<PassiveApproval>&);

} // namespace kr
