// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "cset_rules.hpp"
#include <algorithm>
#include <stdexcept>

namespace kr::detail {
namespace {
using F = CSetField;
using Scope = CSetScope;

void check_selector(const std::string& name) {
    if (name.empty() || name.find_first_of("*?'\\\"") != name.npos ||
        std::ranges::any_of(name, [](unsigned char c) { return c < 32; }))
        throw std::invalid_argument("Unsafe set selector " + name);
}

std::optional<double> value(const CSetView& view, F f) {
    if (!view.contains(f)) return {};
    return std::get<double>(view.at(f).effective);
}

void add_rules(BoundSets& sets, const std::string& net, const CSetView& view, DruEngineConfig& config) {
    const auto selector = "A.NetName == '" + net + "'";
    auto add = [&](std::string name, std::string kind, std::string condition, std::optional<double> min,
                   std::optional<double> opt = {}, std::optional<double> max = {}) {
        if (!min && !opt && !max) return;
        DruRule rule;
        rule.name = "CSet " + net + " " + name;
        rule.condition = selector + condition;
        DruConstraint c;
        c.kind = std::move(kind);
        c.min_um = min;
        c.opt_um = opt;
        c.max_um = max;
        rule.constraints.push_back(std::move(c));
        sets.rules.push_back(std::move(rule));
    };
    add("width", "track_width", "", value(view, F::MinWidthUm), value(view, F::PreferredWidthUm),
        value(view, F::MaxWidthUm));
    add("gap", "diff_pair_gap", "", value(view, F::DiffGapUm));
    add("edge", "edge_clearance", "", value(view, F::CopperToEdgeUm));
    auto spacing = [&](F f, std::string a, std::string b) {
        std::string match = "A.Type == '" + a + "' && B.Type == '" + b + "'";
        if (a != b) match = "(" + match + ") || (A.Type == '" + b + "' && B.Type == '" + a + "')";
        add(cset_field_name(f), "clearance", " && (" + match + ")", value(view, f));
    };
    spacing(F::LineUm, "Track", "Track");
    spacing(F::PadUm, "Track", "Pad");
    spacing(F::ViaUm, "Track", "Via");
    spacing(F::PadToPadUm, "Pad", "Pad");
    if (view.contains(F::PeerClass)) {
        const auto& peer = std::get<std::string>(view.at(F::PeerClass).effective);
        add("class", "clearance", " && B.NetClass == '" + peer + "'", value(view, F::ClassClearanceUm));
    }
    if (view.contains(F::LayerList))
        config.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, net,
            std::get<std::vector<std::string>>(view.at(F::LayerList).effective)});
}
} // namespace

BoundSets bind_sets(const CSetDocument& doc, const KiCadPcb& board, const KiCadDesignRules& rules,
                    const DruRuleEngine& engine, const std::map<WorkbookCell, double>& protected_cells,
                    std::map<F, double> floors, DruEngineConfig& config) {
    const auto fab = engine.active_fab_floor();
    const auto& limits = rules.board_rules;
    auto width = std::max({0.001, fab.min_track_width_um, limits.min_track_width_um.value_or(0)});
    auto gap = std::max(fab.min_clearance_um, limits.min_clearance_um.value_or(0));
    floors[F::CopperToEdgeUm] = std::max(floors[F::CopperToEdgeUm], limits.min_copper_edge_clearance_um.value_or(0));
    BoundSets sets{CSetLibrary(width, gap, floors), {}, {}, {}};
    if (doc.empty()) return sets;
    sets.library.replace(doc);
    // Validate the text before it can enter a rule condition or a one-line deck record.
    (void)doc.to_json();
    if (!doc.approvals.empty()) sets.discovery = discover_passive_xnets(board, doc.approvals);
    std::map<std::string, std::set<std::string>> classes;
    std::set<std::string> nets;
    for (const auto& nc : rules.net_classes) classes[nc.name];
    for (const auto& n : board.nets) {
        if (n.name.empty()) continue;
        nets.insert(n.name);
        for (const auto& nc : engine.net_classes_for(engine.net_index(n.name))) classes[nc].insert(n.name);
    }
    std::map<std::pair<Scope, std::string>, std::set<std::string>> groups;
    std::set<std::tuple<Scope, std::string, F>> assigned;
    // CSetTarget order applies the class first, then bus, pair and verified XNet.
    for (const auto& [target, binding] : doc.bindings) {
        auto members = binding.members;
        const auto scope = target.scope;
        const auto& name = target.name;
        if (scope == Scope::NetClass) {
            if (!members.empty() || !classes.contains(name)) throw std::invalid_argument("Invalid class " + name);
            members = classes.at(name);
        } else if (scope == Scope::XNet) {
            const auto path = std::ranges::find(sets.discovery.paths, name, &PassiveXNet::name);
            if (!members.empty() || path == sets.discovery.paths.end())
                throw std::invalid_argument("No approved XNet for " + name);
            members.insert(path->nets.begin(), path->nets.end());
        } else if (members.empty() || (scope == Scope::DiffPair && members.size() != 2))
            throw std::invalid_argument("Invalid member count for " + name);
        const auto [it, inserted] = groups.emplace(std::pair{scope, name}, members);
        if (!inserted && it->second != members) throw std::invalid_argument("Inconsistent membership for " + name);
        const auto view = sets.library.resolve(target);
        if (view.contains(F::PeerClass)) {
            const auto& peer = std::get<std::string>(view.at(F::PeerClass).effective);
            check_selector(peer);
            if (!classes.contains(peer)) throw std::invalid_argument("Unknown peer class " + peer);
            for (const auto& entry : classes)
                if (entry.first != peer && class_matches(peer, entry.first))
                    throw std::invalid_argument("Ambiguous peer class " + peer);
        }
        for (const auto& net : members) {
            check_selector(net);
            if (!nets.contains(net)) throw std::invalid_argument("Unknown board net " + net);
            for (const auto& [field, cell] : view) {
                if (!assigned.emplace(scope, net, field).second)
                    throw std::invalid_argument("Ambiguous set field for " + net);
                sets.nets[net][field] = cell;
            }
        }
        // A local value must not hide an unsafe ancestor. Check all definitions in this chain.
        auto w = width, g = gap;
        auto local = floors;
        for (const auto& [cell, floor] : protected_cells) {
            auto touches = [&](const std::string& nc) {
                if (scope == Scope::NetClass && name == nc) return true;
                return classes.contains(nc) && std::ranges::any_of(members, [&](const auto& net) {
                    return classes.at(nc).contains(net);
                });
            };
            if (!touches(cell.row) && !touches(cell.other)) continue;
            if (cell.field == "width") w = std::max(w, floor);
            if (cell.field == "clearance") g = std::max(g, floor);
            if (cell.field == "diff_pair_gap") local[F::DiffGapUm] = std::max(local[F::DiffGapUm], floor);
            if (cell.field == "max_skew") local[F::MaxSkewPs] = std::max(local[F::MaxSkewPs], floor);
        }
        if (!config.keep_away_rules.empty() && target.kind != CSetKind::ECSet)
            for (const auto& net : members)
                for (const auto& peer : nets)
                    g = std::max(g, engine.query_keep_away(engine.net_index(net), engine.net_index(peer)).hard_clearance_um);
        if (w > width || g > gap || local != floors)
            CSetLibrary(w, g, local).check(doc, target);
    }
    for (const auto& [net, view] : sets.nets) {
        // A more specific scope can supply just one end of a range.
        CSetLibrary::check_ranges(view);
        for (const auto& other : nets)
            if (other != net && glob_match(net, other)) throw std::invalid_argument("Ambiguous net " + net);
        add_rules(sets, net, view, config);
    }
    // Both the DRU engine and KiCad select the last matching clearance.
    std::stable_sort(sets.rules.begin(), sets.rules.end(), [](const DruRule& a, const DruRule& b) {
        return a.constraints.front().min_um < b.constraints.front().min_um;
    });
    config.extra_rules.insert(config.extra_rules.end(), sets.rules.begin(), sets.rules.end());
    return sets;
}
} // namespace kr::detail
