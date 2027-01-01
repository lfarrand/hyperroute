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
    MaxSkewPs,
    DiffImpedanceOhm,
    MaxViaCount,
    MaxStubUm,
    Topology,
    MinWidthUm,
    PreferredWidthUm,
    MaxWidthUm,
    ViaList,
    LayerList,
    DiffWidthUm,
    DiffGapUm,
    NeckWidthUm,
    NeckGapUm,
    MaxNeckUm,
    LineUm,
    PadUm,
    ViaUm,
    ShapeUm,
    PadToPadUm,
    CopperToEdgeUm,
    PeerClass,
    ClassClearanceUm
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
    bool blue() const { return overridden; }
    bool bold() const { return overridden; }
    bool operator==(const CSetCell&) const = default;
    bool differs() const { return !baseline || effective != *baseline; }
};
using CSetView = std::map<CSetField, CSetCell>;

struct CSetBinding {
    std::string name;
    CSetFields local;
    std::set<std::string> members = {}; // Explicit only for a bus or pair.
};
struct CSetDocument {
    std::map<std::string, CSetTemplate> templates;
    std::map<CSetTarget, CSetBinding> bindings;
    std::vector<PassiveApproval> approvals;
    bool empty() const { return templates.empty() && bindings.empty() && approvals.empty(); }
    std::string to_json() const;
    static CSetDocument from_json(std::string_view json);
};
std::string cset_field_name(CSetField field);
std::string cset_value_text(const CSetValue& value);
std::string cset_scope_name(CSetScope scope);

// Each successful edit records one transaction. Invalid edits throw invalid_argument
// before publication, including edits to an ancestor that invalidate a descendant.
class CSetLibrary {
  public:
    CSetLibrary(double fabrication_width_um, double fabrication_clearance_um,
                std::map<CSetField, double> additional_floors = {});
    static void check_ranges(const CSetView& view);
    void check(const CSetDocument& doc, const CSetTarget& target) const;
    void replace(CSetDocument document);
    const CSetDocument& document() const { return live_; }
    void define(std::string name, CSetTemplate definition);
    void attach(CSetTarget target, std::string name, CSetFields overrides = {});
    void override_fields(const CSetTarget& target, const CSetFields& patch);
    void reset(const CSetTarget& target, std::optional<CSetField> field = {});
    CSetView resolve(const CSetTarget& target) const;
    CSetView diff(const CSetTarget& target) const;
    bool undo();
    bool redo();

  private:
    using Binding = CSetBinding;
    using State = CSetDocument;
    std::map<CSetField, double> floors_;
    State live_;
    std::vector<State> past_, future_;
    CSetView evaluate(const State&, CSetKind, const Binding&) const;
    void publish(State next);
};

} // namespace kr
