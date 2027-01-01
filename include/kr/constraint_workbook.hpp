// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dru_rules.hpp"
#include "kr/cset_xnet_templates.hpp"
#include "kr/stackup_profile_binder.hpp"

#include <compare>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr {

// Item 654. A sparse worksheet over a fixed board snapshot. Empty scope inherits.
// A second class selects a symmetric clearance cell, including the diagonal.
struct WorkbookCell {
    std::string row, field;
    std::string other = {}, layer = {}, region = {};
    auto operator<=>(const WorkbookCell&) const = default;
};

struct WorkbookEdit {
    WorkbookCell cell;
    std::string expression;  // Empty removes the override. Explicit units required.
};

struct WorkbookLimit {
    // um, except min_skew and max_skew (ps). An absent limit is unbounded.
    std::optional<double> value;
    std::string winner;
    RuleSourceKind source = RuleSourceKind::Default;
    bool operator==(const WorkbookLimit&) const = default;
};

struct WorkbookChange {
    std::string field, layer, net, peer;
    WorkbookLimit before, after;
    std::string region = {}, object = {}, other_object = {};
    bool operator==(const WorkbookChange&) const = default;
};

struct WorkbookViolation {
    WorkbookChange change;
    double measured_um;
    bool operator==(const WorkbookViolation&) const = default;
};

class ConstraintWorkbook {
    struct State;
    using Snapshot = std::shared_ptr<const State>;

public:
    struct Preview {
        std::string error;
        std::set<std::string> affected_nets;
        std::set<std::pair<std::string, std::string>> affected_pairs;
        std::vector<WorkbookChange> changes;
        // Matching edits hidden by another winner. These do not affect the net sets.
        std::vector<WorkbookChange> exceptions;
        std::vector<WorkbookViolation> introduced, resolved;
        bool ok() const { return next_ && error.empty(); }
        // Inspect the full precedence trace at any point before committing.
        const DruRuleEngine* staged_engine() const;

    private:
        friend class ConstraintWorkbook;
        Snapshot base_, next_;
    };

    // Floors are trusted, immutable inputs in the field's output unit. Their
    // initial values are also the defaults when an override is removed.
    ConstraintWorkbook(KiCadPcb board, KiCadDesignRules rules, DruEngineConfig config = {},
                       std::map<WorkbookCell, double> floors = {},
                       std::map<CSetField, double> set_floors = {});

    // The formula name is independent of row order. E.g. class.Bus.width.
    static std::string reference(WorkbookCell cell);
    Preview preview(const std::vector<WorkbookEdit>& edits) const;
    Preview preview_sets(const CSetDocument& sets) const;
    const CSetLibrary& sets() const;
    const PassiveDiscovery& xnets() const;
    const std::map<std::string, CSetView>& net_sets() const;
    const std::vector<DruRule>& set_rules() const;
    Preview preview_profile(const RoutingProfile& profile) const;
    // Revalidate against the current material library before handing geometry
    // to a router or delay to a tuner. A stale selection throws invalid_argument.
    ProfileGeometry profile(std::string_view net, std::string_view layer, const StackupModel& current) const;
    SignalTraceProfiles bind_profile(std::string_view net, std::string_view layer, const StackupModel& current,
                                     DiffPairIntent* pair = nullptr) const;
    // Route unconnected pads on this snapshot. A pair starts at its positive net.
    ProfileRoute route_profile(std::string_view net, std::string_view layer, const StackupModel& current,
                               std::optional<DiffPairIntent> pair = {}, int threads = 1) const;
    // Header and row labels address any rectangular subset. The corner is
    // "class" or "clearance". A blank skips the cell, "-" clears it.
    Preview paste(std::string_view table, char delimiter = ',', std::string layer = {}, std::string region = {}) const;
    std::string table(bool matrix, char delimiter = ',', std::string layer = {}, std::string region = {}) const;
    std::string to_json() const;
    Preview preview_json(std::string_view json) const;  // Replace all local edits.

    bool commit(const Preview& staged);
    bool undo();
    bool redo();

    const DruRuleEngine& engine() const;
    // Class fields only. Use engine().explain_rule for pair and spatial queries.
    WorkbookLimit limit(std::string_view net, std::string_view layer, std::string_view field) const;

private:
    using Sheet = std::map<WorkbookCell, std::string>;
    KiCadPcb board_;
    KiCadDesignRules rules_;
    DruEngineConfig config_;
    std::map<WorkbookCell, double> floors_;
    std::set<std::string> classes_;
    std::map<CSetField, double> set_floors_;
    Snapshot live_;
    // Undo history keeps old snapshots alive. A separate token retires exported rates.
    struct Revision {
        std::shared_ptr<const int> token = std::make_shared<const int>(0);
        Revision() = default;
        Revision(const Revision&) {}
        Revision& operator=(const Revision&) { renew(); return *this; }
        void renew() { token = std::make_shared<const int>(0); }
    };
    Revision revision_;
    const KiCadDesignRules& profile_rules() const;
    void check_profile_limits(const DruRuleEngine& engine, int net, const RoutingProfile& profile,
                              const ProfileGeometry& solved) const;
    std::vector<Snapshot> undo_, redo_;

    using Profiles = std::map<std::pair<std::string, std::string>, RoutingProfile>;
    Snapshot compile(const Sheet& sheet, const Profiles& profiles = {},
                     const CSetDocument& sets = {}) const;
    Preview stage(const std::vector<WorkbookEdit>& edits, bool replace, const Profiles* profiles = nullptr,
                  const CSetDocument* sets = nullptr) const;
    void compare(Preview& result) const;
};

}  // namespace kr
