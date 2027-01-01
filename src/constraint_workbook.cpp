// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/constraint_workbook.hpp"
#include "kr/multichannel_rooms.hpp"

#include "assembly_csv.hpp"
#include "cset_rules.hpp"
#include "kr/placement_io.hpp"
#include "kr/rule_formula.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>
#include <span>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Cell = WorkbookCell;
using Values = std::map<Cell, double>;
const std::vector<std::string> fields = {"width",      "clearance",  "via_size", "diff_pair_gap",
                                         "min_length", "max_length", "min_skew", "max_skew"};

Cell canonical(Cell c) {
    if (!c.other.empty() && c.row > c.other) std::swap(c.row, c.other);
    return c;
}

std::string unit(const Cell& c) {
    return c.field.ends_with("_skew") ? "ps" : "um";
}

std::string identifier(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    for (unsigned char ch : text) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) out += ch;
        else {
            out += '_';
            out += hex[ch >> 4];
            out += hex[ch & 15];
        }
    }
    return out;
}

std::string literal(double value, const Cell& cell) {
    char buf[64];
    auto end = std::to_chars(buf, buf + sizeof(buf), value);
    return std::string(buf, end.ptr) + " " + unit(cell);
}

void validate(const Cell& c, const std::set<std::string>& classes, const DruRuleEngine& engine) {
    const auto name = ConstraintWorkbook::reference(c);
    if (!classes.contains(c.row) || (!c.other.empty() && !classes.contains(c.other)) ||
        std::find(fields.begin(), fields.end(), c.field) == fields.end() ||
        (!c.other.empty() && c.field != "clearance") || (!c.region.empty() && c.other.empty()))
        throw std::invalid_argument("invalid cell " + name);
    for (const auto* part : {&c.row, &c.other, &c.layer, &c.region}) {
        if (part == &c.region && c.region.starts_with("InRoom(")) continue;
        if (std::any_of(part->begin(), part->end(), [](unsigned char ch) { return ch < 32; }) ||
            part->find_first_of("*?'\\\r\n") != std::string::npos)
            throw std::invalid_argument("unsafe rule selector " + name);
    }
    for (const auto& name_in_board : classes)
        if ((name_in_board != c.row && class_matches(c.row, name_in_board)) ||
            (!c.other.empty() && name_in_board != c.other && class_matches(c.other, name_in_board)))
            throw std::invalid_argument("ambiguous class selector " + name);
    int layer = engine.layer_index(c.layer);
    if ((!c.layer.empty() && layer < 0) || (!c.region.empty() && !engine.has_rule_area(c.region, layer)))
        throw std::invalid_argument("unknown scope " + name);
}

double minimum(const KiCadBoardRules& rules, const Cell& c) {
    if (c.field == "width") return rules.min_track_width_um.value_or(0);
    if (c.field == "clearance") return rules.min_clearance_um.value_or(0);
    if (c.field == "via_size") return rules.min_via_diameter_um.value_or(0);
    return 0;
}

WorkbookLimit limit_of(const ResolvedScalarRule& rule) {
    return {rule.effective_um, rule.source_name, rule.source_kind};
}

WorkbookLimit effective(const DruRuleEngine& engine, const Values& values, const KiCadDesignRules& native, int net,
                        int layer, const std::string& field) {
    if (field == "width") return limit_of(engine.query_track_width({net, layer, DruItemType::Track, {}, {}}));
    if (field == "via_size") return limit_of(engine.query_via_rules(net, layer, layer).diameter);
    if (field == "clearance") {
        ClearanceQuery q;
        q.net_a = q.net_b = net;
        q.layer_idx = layer;
        q.single_net = true;
        return limit_of(engine.query_clearance(q));
    }
    const auto& classes = engine.net_classes_for(net);
    for (const auto& scope : {engine.layer_name(layer), std::string{}}) {
        if (scope.empty() && !native.layer_constraints.empty() && (field == "diff_pair_gap" || field == "max_skew")) {
            std::vector<std::string> layers;
            for (int l = 0; l < engine.num_layers(); ++l) layers.push_back(engine.layer_name(l));
            for (auto it = native.layer_constraints.rbegin(); it != native.layer_constraints.rend(); ++it) {
                const auto value = field == "max_skew" ? it->max_skew_ps : it->opt_gap_um;
                if (!value || !(dru_layer_mask(it->layer_pattern, layers) & (std::uint64_t{1} << layer))) continue;
                if (!it->net_pattern.empty() && !glob_match(it->net_pattern, engine.net_name(net))) continue;
                if (!it->net_class_pattern.empty() &&
                    std::none_of(classes.begin(), classes.end(),
                                 [&](const auto& name) { return class_matches(it->net_class_pattern, name); }))
                    continue;
                return {value, it->name, RuleSourceKind::LayerConstraint};
            }
        }
        for (const auto& name : classes) {
            auto it = values.find({name, field, {}, scope});
            if (it != values.end())
                return {it->second, ConstraintWorkbook::reference(it->first),
                        scope.empty() ? RuleSourceKind::NetClass : RuleSourceKind::LayerConstraint};
        }
    }
    return {};
}

// A native custom rule of ordinary priority can still make an exception.
// The resolver tests both orientations of pair conditions.
DruRule scoped_rule(const Cell& c, double value) {
    DruRule rule;
    rule.name = ConstraintWorkbook::reference(c);
    rule.layer_filter = c.layer;
    rule.priority = -4 + int(!c.layer.empty()) + 2 * int(!c.region.empty());
    rule.condition = "A.NetClass == '" + c.row + "'";
    if (!c.other.empty()) rule.condition += " && B.NetClass == '" + c.other + "'";
    if (!c.region.empty()) {
        const auto scope = c.region.starts_with("InRoom(") ? c.region : "insideArea('" + c.region + "')";
        rule.condition += " && A." + scope + " && B." + scope;
    }
    DruConstraint constraint;
    constraint.kind = c.field == "via_size" ? "via_diameter" : "clearance";
    constraint.min_um = value;
    rule.constraints.push_back(constraint);
    return rule;
}

void apply(const Cell& c, double value, KiCadDesignRules& rules, DruEngineConfig& config) {
    if (!c.other.empty() || (c.field == "via_size" && !c.layer.empty())) {
        config.extra_rules.push_back(scoped_rule(c, value));
    } else if (!c.layer.empty()) {
        KiCadLayerConstraint lc;
        lc.name = ConstraintWorkbook::reference(c);
        lc.net_class_pattern = c.row;
        lc.layer_pattern = c.layer;
        if (c.field == "width") lc.opt_width_um = value;
        else if (c.field == "clearance") lc.min_clearance_um = value;
        else if (c.field == "diff_pair_gap") lc.opt_gap_um = value;
        else if (c.field == "max_skew") lc.max_skew_ps = value;
        else return;
        rules.layer_constraints.push_back(lc);
    } else {
        for (auto& nc : rules.net_classes) {
            if (nc.name != c.row) continue;
            if (c.field == "width") nc.track_width_um = value;
            if (c.field == "clearance") nc.clearance_um = value;
            if (c.field == "via_size") nc.via_diameter_um = value;
            if (c.field == "diff_pair_gap") nc.diff_pair_gap_um = value;
        }
    }
}

// Equal-specificity scopes must not be settled by map or formula order.
// Index the classes that occur together so disjoint matrix cells never compete.
void check_scopes(const DruRuleEngine& e, const Values& values) {
    std::map<std::string, std::set<std::string>> peers;
    for (int n = 0; n < e.num_nets(); ++n) {
        const auto& names = e.net_classes_for(n);
        for (const auto& name : names) peers[name].insert(names.begin(), names.end());
    }
    std::map<Cell, std::vector<std::string>> seen;
    for (const auto& [c, value] : values) {
        if (c.other.empty() && c.layer.empty()) continue;
        peers[c.row].insert(c.row);
        peers[c.other].insert(c.other);
        for (const auto& row : peers[c.row])
            for (const auto& col : peers[c.other]) {
                auto it = seen.find(canonical({row, c.field, col, c.layer}));
                if (it == seen.end()) continue;
                for (const auto& area : it->second) {
                    if (area.empty() != c.region.empty()) continue;
                    for (int l = 0; l < e.num_layers(); ++l)
                        if ((c.layer.empty() || c.layer == e.layer_name(l)) &&
                            (area.empty() || e.rule_areas_overlap(area, c.region, l)))
                            throw std::invalid_argument("ambiguous scope " + ConstraintWorkbook::reference(c));
                }
            }
        seen[{c.row, c.field, c.other, c.layer}].push_back(c.region);
    }
}

// Both the transaction preview and the final routed intent must respect
// the native rules, including pair-only floors and ceilings.
void apply_pair_profile(const KiCadPcb& board, const KiCadDesignRules& rules, DiffPairIntent& intent,
                        const std::string& layer, const ProfileGeometry& g) {
    intent.preferred_width_um = g.width_um;
    intent.preferred_gap_um = g.gap_um;
    intent.strict_preference = true;
    intent.allowed_layers = {layer};
    const auto resolved = resolve_diff_pair_rules(board, intent, rules, layer);
    if (!resolved.ok || resolved.effective_width_um != g.width_um || resolved.effective_gap_um != g.gap_um)
        throw std::invalid_argument("pair rule conflict for " + intent.name);
}

void check_bounds(const WorkbookLimit& low, const WorkbookLimit& high) {
    if (low.value && high.value && *low.value > *high.value)
        throw std::invalid_argument(low.winner + " exceeds " + high.winner);
}

}  // namespace

struct ConstraintWorkbook::State {
    std::optional<detail::BoundSets> bound;
    Sheet sheet;
    Profiles profiles;
    struct Selection {
        ProfileGeometry solved;
        const RoutingProfile* profile;  // Points into this immutable state's profiles.
    };
    std::map<std::pair<std::string, std::string>, Selection> geometry;
    KiCadDesignRules rules;
    Values values;
    DruRuleEngine engine;
};

const DruRuleEngine* ConstraintWorkbook::Preview::staged_engine() const {
    return ok() ? &next_->engine : nullptr;
}

std::string ConstraintWorkbook::reference(WorkbookCell cell) {
    const auto c = canonical(std::move(cell));
    std::string name = "class." + identifier(c.row) + "." + c.field;
    if (!c.other.empty()) name += ".pair." + identifier(c.other);
    if (!c.layer.empty()) name += ".layer." + identifier(c.layer);
    if (!c.region.empty()) name += ".region." + identifier(c.region);
    return name;
}

ConstraintWorkbook::ConstraintWorkbook(KiCadPcb board, KiCadDesignRules rules, DruEngineConfig config,
                                       std::map<Cell, double> floors, std::map<CSetField, double> set_floors)
    : board_(std::move(board)), rules_(std::move(rules)), config_(std::move(config)),
      set_floors_(std::move(set_floors)) {
    for (const auto& nc : rules_.net_classes)
        if (nc.name.empty() || !classes_.insert(nc.name).second)
            throw std::invalid_argument("ambiguous class " + nc.name);
    if (classes_.insert("Default").second) {
        KiCadNetClass nc;
        nc.name = "Default";
        rules_.net_classes.push_back(nc);
    }
    // Some in-memory boards only name a net on the copper itself.
    std::set<std::string> nets;
    for (const auto& n : board_.nets) nets.insert(n.name);
    auto include = [&](const auto& items) {
        for (const auto& item : items)
            if (!item.net_name.empty() && nets.insert(item.net_name).second) board_.nets.push_back({-1, item.net_name});
    };
    for (const auto& fp : board_.footprints) include(fp.pads);
    include(board_.segments);
    include(board_.arcs);
    include(board_.vias);
    include(board_.zones);
    config_.clearance_metrics.reset();
    for (const auto& [c, value] : floors)
        if (!std::isfinite(value) || value < 0 || !floors_.emplace(canonical(c), value).second)
            throw std::invalid_argument("invalid protected floor " + reference(c));
    live_ = compile({});
}

ConstraintWorkbook::Snapshot ConstraintWorkbook::compile(const Sheet& sheet, const Profiles& profiles,
                                                          const CSetDocument& sets) const {
    auto state = std::make_shared<State>();
    state->sheet = sheet;
    state->profiles = profiles;
    auto rules = rules_;
    auto config = config_;
    auto inputs = sheet;

    // Let a derived limit refer to an unedited native class value.
    for (const auto& nc : rules_.net_classes) {
        auto inherit = [&](const std::string& field, std::optional<double> value) {
            Cell c{nc.name, field};
            if (value) inputs.try_emplace(c, literal(*value, c));
        };
        inherit("width", nc.track_width_um);
        inherit("clearance", nc.clearance_um);
        inherit("via_size", nc.via_diameter_um);
        inherit("diff_pair_gap", nc.diff_pair_gap_um);
    }
    for (const auto& [cell, floor] : floors_) {
        if (sheet.contains(cell)) continue;
        if (inputs.contains(cell)) inputs.at(cell) = "max(" + inputs.at(cell) + "," + literal(floor, cell) + ")";
        else inputs.emplace(cell, literal(floor, cell));
    }
    std::string formulas;
    std::map<std::string, Cell> names;
    for (const auto& [c, expression] : inputs) {
        const auto name = reference(c);
        names.emplace(name, c);
        formulas += name + " " + unit(c) + " = " + expression + "\n";
    }
    if (!inputs.empty()) {
        auto result = evaluate_rule_formulas(formulas);
        if (!result.ok()) throw std::invalid_argument(result.error);
        for (const auto& step : result.trace) {
            const auto& c = names.at(step.name);
            const double v = double(step.effective.numerator) / double(step.effective.denominator);
            state->values[c] = v;
            if (!sheet.contains(c) && !floors_.contains(c)) continue;
            if (v < 0 || (unit(c) == "um" && !valid_length_um(v)) ||
                (v == 0 && (c.field == "width" || c.field == "via_size" || c.field == "clearance")))
                throw std::invalid_argument("out of bounds " + step.name);
            if (v < minimum(rules.board_rules, c)) throw std::invalid_argument("below board floor " + step.name);
            for (const auto& [floor, value] : floors_) {
                const bool same = floor.row == c.row && floor.other == c.other;
                const bool protects_side = floor.other.empty() && (floor.row == c.row || floor.row == c.other);
                if (floor.field == c.field && (same || protects_side) &&
                    (floor.layer.empty() || floor.layer == c.layer ||
                     (!c.other.empty() && c.layer.empty() && (protects_side || !c.region.empty()))) &&
                    (floor.region.empty() || floor.region == c.region) && v < value)
                    throw std::invalid_argument("below protected floor " + step.name);
            }
            if (c.field == "via_size") {
                const auto* nc = rules.find_net_class(c.row);
                const auto drill =
                    std::max(rules.board_rules.min_via_drill_um.value_or(0), nc ? nc->via_drill_um.value_or(0) : 0);
                if (v < drill + 2 * rules.board_rules.min_via_annular_width_um.value_or(0))
                    throw std::invalid_argument("via cannot contain drill and annular ring " + step.name);
            }
            apply(c, v, rules, config);
        }
    }
    state->engine = DruRuleEngine::compile(board_, rules, config);
    if (!state->engine.ok()) throw std::invalid_argument(state->engine.errors().front());
    state->bound = detail::bind_sets(sets, board_, rules, state->engine, floors_, set_floors_, config);
    if (!state->bound->nets.empty()) state->engine = DruRuleEngine::compile(board_, rules, config);
    const auto& e = state->engine;
    if (!e.ok()) throw std::invalid_argument(e.errors().front());
    check_scopes(e, state->values);
    for (const auto& [c, v] : state->values) {
        if (sheet.contains(c) || floors_.contains(c)) validate(c, classes_, e);
        if (c.field.starts_with("min_") || c.field.starts_with("max_")) {
            const auto suffix = c.field.substr(3);
            auto get = [&](const std::string& prefix) -> WorkbookLimit {
                Cell addr{c.row, prefix + suffix, {}, c.layer};
                if (!state->values.contains(addr)) addr.layer.clear();
                auto it = state->values.find(addr);
                return it == state->values.end() ? WorkbookLimit{} : WorkbookLimit{it->second, reference(addr)};
            };
            check_bounds(get("min"), get("max"));
        }
    }
    for (const auto& [scope, profile] : state->profiles) {
        const auto& [row, layer] = scope;
        detail::check_profile_stack(board_, profile);
        const auto solved = solve_routing_profile(profile);
        if (!sheet.contains({row, "width", {}, layer}) || !sheet.contains({row, "diff_pair_gap", {}, layer}))
            throw std::invalid_argument("incomplete profile geometry");
        const int index = e.layer_index(layer);
        bool matched = false;
        for (const auto& net : board_.nets) {
            const int id = e.net_index(net.name);
            if (id < 0) continue;
            const auto& classes = e.net_classes_for(id);
            if (std::find(classes.begin(), classes.end(), row) == classes.end()) continue;
            matched = true;
            check_profile_limits(e, id, profile, solved);
            const auto gap = effective(e, state->values, rules_, id, index, "diff_pair_gap");
            const auto clearance = effective(e, state->values, rules_, id, index, "clearance");
            if (gap.value != solved.gap_um || clearance.value.value_or(0) > solved.gap_um)
                throw std::invalid_argument("profile conflicts with effective rules for " + net.name);
            if (!state->geometry.emplace(std::make_pair(net.name, layer), State::Selection{solved, &profile}).second)
                throw std::invalid_argument("ambiguous profile for " + net.name);
        }
        if (!matched) throw std::invalid_argument("profile class has no board nets");
    }
    if (!profiles.empty()) {
        for (const auto& pair : discover_diff_pairs_by_name(board_)) {
            for (const auto& layer : board_.copper_layer_names()) {
                const auto p = state->geometry.find({pair.net_p, layer});
                const auto n = state->geometry.find({pair.net_n, layer});
                if (p == state->geometry.end() || n == state->geometry.end()) continue;
                if (p->second.profile != n->second.profile)
                    throw std::invalid_argument("pair spans different profile selections");
                auto intent = pair;
                detail::check_pair_clearance(e, intent, layer, p->second.solved.gap_um);
                apply_pair_profile(board_, rules, intent, layer, p->second.solved);
            }
        }
        state->rules = std::move(rules);
    }
    return state;
}

const CSetLibrary& ConstraintWorkbook::sets() const { return live_->bound->library; }
const PassiveDiscovery& ConstraintWorkbook::xnets() const { return live_->bound->discovery; }
const std::map<std::string, CSetView>& ConstraintWorkbook::net_sets() const { return live_->bound->nets; }
const std::vector<DruRule>& ConstraintWorkbook::set_rules() const { return live_->bound->rules; }

ConstraintWorkbook::Preview ConstraintWorkbook::preview_sets(const CSetDocument& doc) const {
    return stage({}, false, nullptr, &doc);
}

const DruRuleEngine& ConstraintWorkbook::engine() const {
    return live_->engine;
}

WorkbookLimit ConstraintWorkbook::limit(std::string_view net, std::string_view layer, std::string_view field) const {
    if (engine().net_index(net) < 0 || engine().layer_index(layer) < 0 ||
        std::find(fields.begin(), fields.end(), field) == fields.end())
        throw std::invalid_argument("invalid workbook query");
    if (field == "max_skew" || field == "diff_pair_gap") {
        const auto it = net_sets().find(std::string(net));
        const auto key = field == "max_skew" ? CSetField::MaxSkewPs : CSetField::DiffGapUm;
        if (it != net_sets().end() && it->second.contains(key)) {
            const auto& cell = it->second.at(key);
            return {std::get<double>(cell.effective), cell.overridden ? "local" : cell.source, RuleSourceKind::CustomDruRule};
        }
    }
    return effective(engine(), live_->values, rules_, engine().net_index(net), engine().layer_index(layer),
                     std::string(field));
}

namespace {

ConstraintWorkbook::Preview rejected(const std::string& reason) {
    ConstraintWorkbook::Preview p;
    p.error = reason;
    return p;
}

// Accept the same literal in different units on opposite sides. Distinct
// formulas that happen to agree today would be ambiguous after a later edit.
bool equivalent(const std::string& a, const std::string& b) {
    if (a == b) return true;
    if (a.find_first_of("()+*/") != std::string::npos || b.find_first_of("()+*/") != std::string::npos) return false;
    auto result = evaluate_rule_formulas("class.a um = " + a + "\nclass.b um = " + b);
    return result.ok() && result.trace[0].effective == result.trace[1].effective;
}

void check_delimiter(char delimiter) {
    if (delimiter != ',' && delimiter != '\t') throw std::invalid_argument("expected CSV or TSV");
}

void swap_separators(std::string& input) {
    for (auto& c : input) {
        if (c == ',') c = '\t';
        else if (c == '\t') c = ',';
    }
}

std::string quoted_field(const std::string& input, char delimiter) {
    if (input.find(delimiter) == std::string::npos && input.find('"') == std::string::npos) return input;
    std::string out = "\"";
    for (char c : input) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + '"';
}

}  // namespace

ConstraintWorkbook::Preview ConstraintWorkbook::stage(const std::vector<WorkbookEdit>& edits, bool replace,
                                                        const Profiles* profiles, const CSetDocument* document) const {
    try {
        Sheet patch;
        for (const auto& edit : edits) {
            validate(edit.cell, classes_, engine());
            Cell c = canonical(edit.cell);
            const auto& expr = edit.expression;
            if (std::any_of(expr.begin(), expr.end(), [](unsigned char ch) { return ch < 32 && ch != '\t'; }))
                throw std::invalid_argument("control character in " + reference(c));
            auto [it, fresh] = patch.emplace(c, expr);
            if (!fresh && !equivalent(it->second, expr))
                throw std::invalid_argument("conflicting entries for " + reference(c));
            if (!fresh && expr < it->second) it->second = expr;
        }
        Sheet sheet = replace ? Sheet{} : live_->sheet;
        for (const auto& [c, expr] : patch) {
            if (expr.empty()) sheet.erase(c);
            else sheet[c] = expr;
        }
        Preview p;
        p.base_ = live_;
        const Profiles empty;
        const auto& bindings = profiles ? *profiles : replace ? empty : live_->profiles;
        const CSetDocument blank;
        const auto& doc = document ? *document : replace ? blank : sets().document();
        p.next_ = !profiles && !document && sheet == live_->sheet &&
                  (!replace || (live_->profiles.empty() && sets().document().empty())) ?
                      live_ : compile(sheet, bindings, doc);
        if (profiles)
            for (const auto& [key, geometry] : p.next_->geometry) p.affected_nets.insert(key.first);
        if (p.next_ != live_) compare(p);
        return p;
    } catch (const std::invalid_argument& e) {
        return rejected(e.what());
    }
}

ConstraintWorkbook::Preview ConstraintWorkbook::preview(const std::vector<WorkbookEdit>& edits) const {
    return stage(edits, false);
}

ConstraintWorkbook::Preview ConstraintWorkbook::preview_profile(const RoutingProfile& profile) const {
    Preview result;
    try {
        const auto solved = solve_routing_profile(profile);
        const Cell width{profile.net_class, "width", {}, profile.layer};
        const Cell gap{profile.net_class, "diff_pair_gap", {}, profile.layer};
        auto bindings = live_->profiles;
        bindings[{profile.net_class, profile.layer}] = profile;
        result = stage({{width, literal(solved.width_um, width)}, {gap, literal(solved.gap_um, gap)}},
                       false, &bindings);
    } catch (const std::invalid_argument& e) {
        result.error = e.what();
    }
    if (!result.ok()) {
        for (int i = 0; i < engine().num_nets(); ++i) {
            const auto& classes = engine().net_classes_for(i);
            if (std::find(classes.begin(), classes.end(), profile.net_class) != classes.end())
                result.affected_nets.insert(engine().net_name(i));
        }
    }
    return result;
}

ProfileGeometry ConstraintWorkbook::profile(std::string_view net, std::string_view layer,
                                             const StackupModel& current) const {
    const auto it = live_->geometry.find({std::string(net), std::string(layer)});
    if (it == live_->geometry.end()) throw std::invalid_argument("unassessed net or layer");
    if (it->second.profile->stack.to_json() != current.to_json())
        throw std::invalid_argument("stale profile material or layer");
    return it->second.solved;
}

const KiCadDesignRules& ConstraintWorkbook::profile_rules() const {
    return live_->rules;
}

SignalTraceProfiles ConstraintWorkbook::bind_profile(std::string_view net, std::string_view layer,
                                                     const StackupModel& current, DiffPairIntent* pair) const {
    const auto g = profile(net, layer, current);
    const auto& d = pair ? g.pair.delay : g.single.delay;
    SignalTraceProfile rate{g.width_um, d.ps_per_mm, d.effective_er};
    SignalTraceProfiles rates;
    const auto& selected = *live_->geometry.at({std::string(net), std::string(layer)}).profile;
    auto protect = [&] {
        detail::protect_profile_rates(rates, selected, rules_, board_.stackup.has_stackup, revision_.token);
    };
    if (!pair) {
        rates[{std::string(net), std::string(layer)}] = rate;
        protect();
        return rates;
    }
    auto intent = *pair;
    profile(intent.net_n, layer, current);
    if (live_->geometry.at({intent.net_n, std::string(layer)}).profile != &selected)
        throw std::invalid_argument("pair spans different profile selections");
    if (intent.net_p != net || intent.net_p == intent.net_n ||
        (!intent.allowed_layers.empty() &&
         std::find(intent.allowed_layers.begin(), intent.allowed_layers.end(), layer) == intent.allowed_layers.end()))
        throw std::invalid_argument("pair profile mismatch");
    detail::bind_reference_layers(intent, selected);
    detail::check_pair_clearance(engine(), intent, std::string(layer), g.gap_um);
    apply_pair_profile(board_, live_->rules, intent, std::string(layer), g);
    rate.gap_um = g.gap_um;
    rate.mate = intent.net_n;
    rates[{intent.net_p, std::string(layer)}] = rate;
    rate.mate = intent.net_p;
    rates[{intent.net_n, std::string(layer)}] = rate;
    protect();
    *pair = std::move(intent);
    return rates;
}

ConstraintWorkbook::Preview ConstraintWorkbook::paste(std::string_view table, char delimiter, std::string layer,
                                                      std::string region) const {
    try {
        check_delimiter(delimiter);
        std::string input(table);
        if (delimiter == '\t') swap_separators(input);
        auto rows = detail::read_csv(input, "constraint workbook", true);
        if (delimiter == '\t')
            for (auto& row : rows)
                for (auto& item : row) swap_separators(item);
        if (rows.size() < 2 || rows.front().size() < 2) return rejected("empty worksheet");
        const auto& header = rows.front();
        const bool matrix = header.front() == "clearance";
        if (!matrix && header.front() != "class") return rejected("unknown worksheet");
        std::set<std::string> labels(header.begin() + 1, header.end());
        if (labels.size() + 1 != header.size() || labels.contains("")) return rejected("ambiguous columns");
        std::set<std::string> seen;
        std::vector<WorkbookEdit> edits;
        for (std::size_t i = 1; i < rows.size(); ++i) {
            const auto& row = rows[i];
            if (row.size() != header.size() || !seen.insert(row.front()).second)
                return rejected("ragged or duplicate worksheet row " + std::to_string(i + 1));
            for (std::size_t j = 1; j < row.size(); ++j) {
                Cell c{row.front(), matrix ? "clearance" : header[j], matrix ? header[j] : "", layer, region};
                validate(c, classes_, engine());
                if (!row[j].empty()) edits.push_back({c, row[j] == "-" ? "" : row[j]});
            }
        }
        return preview(edits);
    } catch (const std::invalid_argument& e) {
        return rejected(e.what());
    }
}

std::string ConstraintWorkbook::table(bool matrix, char delimiter, std::string layer, std::string region) const {
    check_delimiter(delimiter);
    const std::vector<std::string> columns =
        matrix ? std::vector<std::string>(classes_.begin(), classes_.end()) : fields;
    std::string out = matrix ? "clearance" : "class";
    for (const auto& col : columns) out += delimiter + quoted_field(col, delimiter);
    for (const auto& row : classes_) {
        out += "\n" + quoted_field(row, delimiter);
        for (const auto& col : columns) {
            auto c = canonical({row, matrix ? "clearance" : col, matrix ? col : "", layer, region});
            out += delimiter;
            if (auto it = live_->sheet.find(c); it != live_->sheet.end()) out += quoted_field(it->second, delimiter);
            else if (auto vit = live_->values.find(c); vit != live_->values.end()) out += literal(vit->second, c);
        }
    }
    return out + "\n";
}

std::string ConstraintWorkbook::to_json() const {
    std::string out = "{\"schema_version\":1,\"cells\":[";
    for (const auto& [c, expr] : live_->sheet) {
        if (out.back() != '[') out += ',';
        out += "[" + quote_kicad_string(c.row) + "," + quote_kicad_string(c.field) + "," + quote_kicad_string(c.other) +
               "," + quote_kicad_string(c.layer) + "," + quote_kicad_string(c.region) + "," + quote_kicad_string(expr) +
               "]";
    }
    if (!live_->profiles.empty()) {
        out += R"(],"profiles":[)";
        for (const auto& [scope, profile] : live_->profiles) {
            if (out.back() != '[') out += ',';
            out += quote_kicad_string(profile.to_json());
        }
    }
    out += ']';
    if (!sets().document().empty()) out += R"(,"sets":)" + quote_kicad_string(sets().document().to_json());
    return out + "}";
}

ConstraintWorkbook::Preview ConstraintWorkbook::preview_json(std::string_view json) const {
    try {
        const auto root = rule_json::parse(json, {"schema_version", "cells", "profiles", "sets"});
        std::vector<WorkbookEdit> edits;
        for (const auto& item : rule_json::get(root, "cells", rule_json::Kind::Array).arr_val) {
            const auto& v = item.arr_val;
            if (v.size() != 6 ||
                std::any_of(v.begin(), v.end(), [](const auto& x) { return x.kind != rule_json::Kind::String; }))
                return rejected("invalid JSON workbook cell");
            edits.push_back(
                {{v[0].str_val, v[1].str_val, v[2].str_val, v[3].str_val, v[4].str_val}, rule_json::text(v[5])});
        }
        std::optional<CSetDocument> doc;
        if (root.obj_val.contains("sets")) doc = CSetDocument::from_json(rule_json::text(root, "sets"));
        if (!root.obj_val.contains("profiles")) return stage(edits, true, nullptr, doc ? &*doc : nullptr);
        Profiles profiles;
        for (const auto& item : rule_json::get(root, "profiles", rule_json::Kind::Array).arr_val) {
            const auto p = RoutingProfile::from_json(rule_json::text(item));
            if (!profiles.emplace(std::make_pair(p.net_class, p.layer), p).second)
                return rejected("duplicate profile scope");
        }
        return stage(edits, true, &profiles, doc ? &*doc : nullptr);
    } catch (const std::invalid_argument& e) {
        return rejected(e.what());
    }
}

bool ConstraintWorkbook::commit(const Preview& p) {
    if (!p.ok() || p.base_ != live_) return false;
    if (live_ != p.next_) {
        undo_.push_back(live_);
        revision_.renew();
        live_ = p.next_;
        redo_.clear();
    }
    return true;
}

bool ConstraintWorkbook::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(live_);
    revision_.renew();
    live_ = undo_.back();
    undo_.pop_back();
    return true;
}

bool ConstraintWorkbook::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(live_);
    revision_.renew();
    live_ = redo_.back();
    redo_.pop_back();
    return true;
}

namespace {

struct Copper {
    int net = -1;
    std::string id, pad, ref;
    DruItemType type = DruItemType::Track;
    std::uint64_t mask = 0;
    Shape shape;
    std::vector<Shape> parts;
    Box box;
    const KiCadArc* arc = nullptr;
    std::optional<Vec2> point;
    std::optional<std::pair<Vec2, Vec2>> segment;
};

std::vector<Copper> copper_on_board(const KiCadPcb& board, const DruRuleEngine& e) {
    std::vector<std::string> layers;
    for (int l = 0; l < e.num_layers(); ++l) layers.push_back(e.layer_name(l));
    std::vector<Copper> items;
    auto add = [&](const auto& item, DruItemType type, const std::vector<std::string>& names, Shape shape) -> Copper& {
        auto& obj = items.emplace_back();
        obj.net = e.net_index(item.net_name);
        obj.id = item.uuid.empty() ? "#" + std::to_string(items.size()) : item.uuid;
        obj.type = type;
        for (const auto& name : names) obj.mask |= dru_layer_mask(name, layers);
        obj.shape = std::move(shape);
        obj.box = obj.shape.bbox();
        return obj;
    };
    auto track = [&](const KiCadSegment& s) -> Copper& {
        auto& obj = add(s, DruItemType::Track, {s.layer}, Shape::capsule(s.start_um, s.end_um, s.width_um / 2));
        obj.segment = {s.start_um, s.end_um};
        return obj;
    };
    for (const auto& s : board.segments) track(s);
    for (const auto& arc : board.arcs) {
        auto& obj = track(arc);
        obj.arc = &arc;
        obj.point = arc.mid_um;
        // A chord's box can miss the crest. The arc length bounds its reach.
        obj.box = obj.box.inflated(arc.length_um());
    }
    for (const auto& v : board.vias) {
        auto span = v.span_layers;
        if (span.empty()) {
            int a = e.layer_index(v.start_layer), b = e.layer_index(v.end_layer);
            if (a < 0 || b < 0) span = layers;
            else
                for (int i = std::min(a, b); i <= std::max(a, b); ++i) span.push_back(layers[i]);
        }
        add(v, DruItemType::Via, span, Shape::circle(v.position_um, v.size_um / 2)).point = v.position_um;
    }
    for (const auto& fp : board.footprints) {
        std::vector<const KiCadSExpr*> nodes;
        if (fp.top_level_index < board.root.size()) nodes = board.root.items[fp.top_level_index].find_all("pad");
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& p = fp.pads[i];
            const auto& span = !p.has_layer_list && p.copper_layers.empty() ? layers : p.copper_layers;
            auto& obj = add(p, DruItemType::Pad, span, p.copper_shape_world());
            obj.pad = p.uuid;
            obj.ref = fp.reference;
            obj.point = p.position_um;
            if (p.pad_shape == "roundrect" && p.roundrect_rratio.value_or(0) > 0) {
                const auto center = p.position_um + rotate(p.drill_offset_um, -p.rotation_deg);
                const double radius = std::min(p.size_um.x, p.size_um.y) * std::min(0.5, *p.roundrect_rratio);
                append_rounded_rect_shapes(center, p.size_um, radius, p.rotation_deg, obj.parts);
            } else if (p.pad_shape == "custom" && i < nodes.size()) {
                bool complete = false;
                obj.parts = extract_pad_copper_shapes(p, nodes[i], complete);
                if (!complete) throw std::invalid_argument("incomplete custom pad geometry " + obj.id);
                for (const auto& part : obj.parts) obj.box.add(part.bbox());
            }
        }
    }
    for (const auto& z : board.zones)
        for (const auto& poly : z.filled_polygons) {
            if (poly.pts_um.size() < 3) continue;
            auto& obj = add(z, DruItemType::Zone, {poly.layer}, Shape::polygon(poly.pts_um));
            obj.point = poly.pts_um.front();
        }
    std::stable_sort(items.begin(), items.end(),
                     [](const auto& a, const auto& b) { return std::tie(a.box.x0, a.id) < std::tie(b.box.x0, b.id); });
    return items;
}

double gap(const Copper& a, const Copper& b) {
    if (a.arc && b.arc) return std::max(0., a.arc->arc_distance_um(*b.arc) - a.shape.r - b.shape.r);
    if (b.arc) return gap(b, a);
    auto shapes = [](const Copper& item) {
        return item.parts.empty() ? std::span<const Shape>(&item.shape, 1) : std::span<const Shape>(item.parts);
    };
    double distance = std::numeric_limits<double>::infinity();
    for (const auto& shape : shapes(b)) {
        if (a.arc) distance = std::min(distance, a.arc->distance_to_shape_um(shape) - a.shape.r);
        else
            for (const auto& part : shapes(a)) distance = std::min(distance, dist_shape_shape(part, shape));
    }
    return std::max(0., distance);
}

ClearanceQuery pair_query(const Copper& a, const Copper& b, int layer) {
    ClearanceQuery q;
    q.layer_idx = layer;
    q.net_a = a.net;
    q.type_a = a.type;
    q.point_um = a.point;
    q.segment_um = a.segment;
    q.pad_uuid_a = a.pad;
    q.footprint_ref_a = a.ref;
    q.layer_mask_a = std::uint64_t{1} << layer;
    q.net_b = b.net;
    q.type_b = b.type;
    q.point_b_um = b.point;
    q.segment_b_um = b.segment;
    q.pad_uuid_b = b.pad;
    q.footprint_ref_b = b.ref;
    q.layer_mask_b = q.layer_mask_a;
    return q;
}

void report(ConstraintWorkbook::Preview& p, WorkbookChange change) {
    if (change.before == change.after) {
        p.exceptions.push_back(std::move(change));
        return;
    }
    if (!change.net.empty()) p.affected_nets.insert(change.net);
    if (!change.peer.empty()) {
        p.affected_nets.insert(change.peer);
        if (!change.net.empty()) p.affected_pairs.insert(std::minmax(change.net, change.peer));
    }
    p.changes.push_back(std::move(change));
}

void violation(ConstraintWorkbook::Preview& p, const DruRuleEngine& e, int layer, const Copper& a, const Copper* b,
               double measured, const ResolvedScalarRule& old, const ResolvedScalarRule& now) {
    auto fails = [measured, b](const auto& rule) {
        // The nominal set width is a routing target. Only the bounds are DRC limits.
        const auto low = !b && rule.source_name.starts_with("CSet ") ? rule.min_um.value_or(0.) : rule.effective_um;
        return measured + kZeroGap < low || (!b && rule.max_um && measured > *rule.max_um + kZeroGap);
    };
    if (fails(old) == fails(now)) return;
    WorkbookChange change{b ? "clearance" : "width",
                          e.layer_name(layer),
                          e.net_name(a.net),
                          b ? e.net_name(b->net) : "",
                          limit_of(old),
                          limit_of(now),
                          {},
                          a.id,
                          b ? b->id : ""};
    if (b && change.peer < change.net) {
        std::swap(change.net, change.peer);
        std::swap(change.object, change.other_object);
    }
    (fails(now) ? p.introduced : p.resolved).push_back({change, measured});
    report(p, std::move(change));
}

void check_copper(ConstraintWorkbook::Preview& p, const KiCadPcb& board, const DruRuleEngine& old,
                  const DruRuleEngine& now, bool clearance) {
    const auto items = copper_on_board(board, old);
    // Pad and footprint overrides are immutable, so they cannot change a
    // violation outside this bound. Scan only neighbours on shared layers.
    const double reach = std::max(old.pair_clearance_bound_um(), now.pair_clearance_bound_um());
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& a = items[i];
        if (a.type == DruItemType::Track) {
            for (int l = 0; l < old.num_layers(); ++l)
                if (a.mask & (std::uint64_t{1} << l)) {
                    WidthQuery q{a.net, l, a.type, a.point, a.segment};
                    violation(p, old, l, a, nullptr, a.shape.r * 2, old.query_track_width(q), now.query_track_width(q));
                }
        }
        if (!clearance) continue;
        const auto box = a.box.inflated(reach);
        for (std::size_t j = i + 1; j < items.size() && items[j].box.x0 <= box.x1; ++j) {
            const auto& b = items[j];
            const auto shared = a.mask & b.mask;
            if (!shared || (a.net == b.net && a.net >= 0) || b.box.y0 > box.y1 || b.box.y1 < box.y0) continue;
            const double distance = gap(a, b);
            if (distance >= reach) continue;
            for (int l = 0; l < old.num_layers(); ++l)
                if (shared & (std::uint64_t{1} << l)) {
                    auto q = pair_query(a, b, l);
                    violation(p, old, l, a, &b, distance, old.query_clearance(q), now.query_clearance(q));
                }
        }
    }
}

}  // namespace

void ConstraintWorkbook::compare(Preview& p) const {
    const auto& old = engine();
    const auto& now = p.next_->engine;
    // Use evaluated cells, so a change to a formula input also reaches every
    // dependent column. A width-only edit needs no net-pair enumeration.
    std::set<Cell> changed;
    auto collect = [&](const Values& a, const Values& b) {
        for (const auto& [c, v] : a)
            if (!b.contains(c) || b.at(c) != v) changed.insert(c);
    };
    collect(live_->values, p.next_->values);
    collect(p.next_->values, live_->values);
    // Only consider board nets. The rule engine also interns project
    // assignments that may refer to nets removed from the board.
    std::set<int> nets;
    std::map<std::string, std::set<int>> members;
    for (const auto& n : board_.nets) {
        const int id = old.net_index(n.name);
        if (id < 0 || !nets.insert(id).second) continue;
        for (const auto& name : old.net_classes_for(id)) members[name].insert(id);
    }
    std::map<std::string, std::optional<Vec2>> probes{{"", {}}};
    auto regions = [&](const auto& areas) {
        for (const auto& area : areas)
            if (!area.name.empty() && !area.outline_um.empty()) probes.emplace(area.name, area.outline_um.front());
    };
    regions(board_.zones);
    regions(config_.extra_rule_areas);
    for (const auto& area : config_.extra_rule_areas)
        if (area.is_room) probes.emplace(room_scope(area.name), area.outline_um.at(0));
    std::set<int> widths, clearances;
    auto compare_sets = [&](const auto& before, const auto& after) {
        for (const auto& [net, view] : before) {
            auto peer = after.find(net);
            for (const auto& [field, cell] : view) {
                if (peer != after.end() && peer->second.contains(field) &&
                    peer->second.at(field).effective == cell.effective) continue;
                p.affected_nets.insert(net);
                if (field == CSetField::MinWidthUm || field == CSetField::PreferredWidthUm ||
                    field == CSetField::MaxWidthUm) widths.insert(old.net_index(net));
                if (field >= CSetField::LineUm) clearances.insert(old.net_index(net));
            }
        }
    };
    compare_sets(net_sets(), p.next_->bound->nets);
    compare_sets(p.next_->bound->nets, net_sets());
    bool width = !widths.empty(), clearance = !clearances.empty();
    for (int l = 0; l < old.num_layers(); ++l) {
        const auto& layer = old.layer_name(l);
        std::set<std::pair<int, std::string>> singles;
        std::set<std::tuple<int, int, std::string>> pairs;
        for (int a : widths) singles.emplace(a, "width");
        for (int a : clearances)
            for (int b : nets)
                if (a != b) pairs.emplace(std::min(a, b), std::max(a, b), "");
        for (const auto& c : changed) {
            if (!c.layer.empty() && c.layer != layer) continue;
            width |= c.field == "width";
            clearance |= c.field == "clearance";
            const auto& peers = c.other.empty() ? nets : members[c.other];
            for (int a : members[c.row]) {
                if (c.other.empty()) singles.emplace(a, c.field);
                if (c.field != "clearance") continue;
                for (int b : peers) {
                    if (a == b) continue;
                    for (const auto& [name, point] : probes) {
                        if (!c.region.empty() && c.region != name) continue;
                        if (point && !old.has_rule_area(name, l)) continue;
                        pairs.emplace(std::min(a, b), std::max(a, b), name);
                    }
                }
            }
        }
        for (const auto& [a, field] : singles) {
            auto after = [&](const std::string& f) { return effective(now, p.next_->values, rules_, a, l, f); };
            if (field.ends_with("_length")) check_bounds(after("min_length"), after("max_length"));
            if (field.ends_with("_skew")) check_bounds(after("min_skew"), after("max_skew"));
            report(
                p,
                {field, layer, old.net_name(a), {}, effective(old, live_->values, rules_, a, l, field), after(field)});
        }
        for (const auto& [a, b, name] : pairs) {
            ClearanceQuery q;
            q.net_a = a;
            q.net_b = b;
            q.layer_idx = l;
            q.point_um = probes.at(name);
            report(p, {"clearance", layer, old.net_name(a), old.net_name(b), limit_of(old.query_clearance(q)),
                       limit_of(now.query_clearance(q)), name});
        }
    }
    if (width || clearance) check_copper(p, board_, old, now, clearance);
}

}  // namespace kr
