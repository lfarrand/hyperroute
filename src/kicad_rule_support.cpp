// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad_rule_support.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

#include "kr/board.hpp"
#include "kr/dru_rules.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_rules.hpp"
#include "kr/rule_coverage.hpp"

namespace kr {

namespace {

using Cell = RuleStageCell;
constexpr Cell kNone{};
constexpr std::string_view kHoleLimit = "it has full effect only at the holes of pads without a net";
// The two gap types have their own reader (src/placement_rules.cpp), and not the rule engine.
constexpr Cell kCourtyardGap{"min", "", "", "", RuleFeature::None, ""};
constexpr Cell kPhysicalGap{"min", "", "", "it compares only courtyards with courtyards and with Edge.Cuts",
                            RuleFeature::None, ""};

// The type names and the arguments come from the KiCad 10.0 manual (PCB Editor, "Custom rule
// syntax") and from drc_rule_parser.cpp of KiCad 10.0.9. Both were read on 2026-12-23.
// Cells: placement, routing, audit.
constexpr KiCadRuleSupport kTable[] = {
    {"annular_width", "min max", "RA", RuleOrigin::Manual, {}},
    {"assertion", "expression", "", RuleOrigin::Manual, {}},
    {"bridged_mask", "", "", RuleOrigin::Manual, {}},
    {"clearance", "min", "PRA", RuleOrigin::Manual,
     {{kNone,
       Cell{"min", "track via", "pad", "", RuleFeature::DiffPairStage, "max"},
       Cell{"min", "track via pad", "zone", "", RuleFeature::None, ""}}}},
    {"connection_width", "min", "RA", RuleOrigin::Manual, {}},
    {"courtyard_clearance", "min", "PA", RuleOrigin::Manual, {{kCourtyardGap, kNone, kCourtyardGap}}},
    {"creepage", "min", "RA", RuleOrigin::Manual, {}},
    {"diff_pair_gap", "min opt max", "RA", RuleOrigin::Manual,
     {{kNone, Cell{"", "", "", "", RuleFeature::DiffPairStage, "min opt max"},
       Cell{"", "", "", "it sets the target gap of a channel, but does not check the gap", RuleFeature::Channels,
            "min opt max"}}}},
    {"diff_pair_uncoupled", "max", "RA", RuleOrigin::Manual,
     {{kNone, Cell{"", "", "", "", RuleFeature::DiffPairStage, "max"}, kNone}}},
    {"disallow", "track via through_via micro_via blind_via buried_via pad zone text graphic hole footprint",
     "PRA", RuleOrigin::Manual,
     {{kNone, Cell{"track via through_via blind_via buried_via micro_via hole", "", "", "", RuleFeature::None, ""},
       Cell{"track via through_via blind_via buried_via micro_via zone hole", "", "", "", RuleFeature::None, ""}}}},
    {"edge_clearance", "min", "PRA", RuleOrigin::Manual,
     {{kNone, kNone, Cell{"", "", "", "", RuleFeature::Teardrops, "min"}}}},
    {"hole_clearance", "min", "PRA", RuleOrigin::Manual,
     {{kNone, Cell{"min|opt", "", "", kHoleLimit, RuleFeature::None, ""},
       Cell{"", "", "", "", RuleFeature::Teardrops, "min"}}}},
    {"hole_size", "min opt max", "RA", RuleOrigin::Manual,
     {{kNone, Cell{"min", "via", "", "it checks only the drills of routed vias", RuleFeature::None, ""}, kNone}}},
    {"hole_to_hole", "min", "PRA", RuleOrigin::Manual,
     {{kNone, Cell{"min|opt", "", "", "", RuleFeature::None, ""}, kNone}}},
    {"length", "min opt max", "RA", RuleOrigin::Manual, {}},
    {"min_resolved_spokes", "value", "RA", RuleOrigin::Manual, {}},
    {"physical_clearance", "min", "PRA", RuleOrigin::Manual, {{kPhysicalGap, kNone, kPhysicalGap}}},
    {"physical_hole_clearance", "min", "PRA", RuleOrigin::Manual, {}},
    {"silk_clearance", "min", "", RuleOrigin::Manual, {}},
    {"skew", "min opt max within_diff_pairs", "RA", RuleOrigin::Manual, {}},
    {"solder_mask_expansion", "opt", "", RuleOrigin::Manual, {}},
    {"solder_mask_sliver", "min", "", RuleOrigin::ParserOnly, {}},
    {"solder_paste_abs_margin", "opt", "", RuleOrigin::Manual, {}},
    {"solder_paste_rel_margin", "opt", "", RuleOrigin::Manual, {}},
    {"text_height", "min max", "", RuleOrigin::Manual, {}},
    {"text_thickness", "min max", "", RuleOrigin::Manual, {}},
    {"thermal_relief_gap", "min", "RA", RuleOrigin::Manual, {}},
    {"thermal_spoke_width", "opt", "RA", RuleOrigin::Manual, {}},
    {"track_angle", "min max", "RA", RuleOrigin::Manual, {}},
    {"track_segment_length", "min max", "RA", RuleOrigin::Manual, {}},
    {"track_width", "min opt max", "RA", RuleOrigin::Manual,
     {{kNone, Cell{"min opt max", "track", "", "", RuleFeature::None, ""}, kNone}}},
    {"uncoupled_length", "max", "RA", RuleOrigin::HyperRoute, {}},
    {"via_count", "min max", "RA", RuleOrigin::Manual, {}},
    {"via_dangling", "", "RA", RuleOrigin::Manual, {}},
    {"via_diameter", "min opt max", "RA", RuleOrigin::Manual,
     {{kNone, Cell{"min", "via", "", "", RuleFeature::None, ""}, kNone}}},
    {"via_drill", "min opt max", "RA", RuleOrigin::HyperRoute,
     {{kNone, Cell{"min", "via", "", "", RuleFeature::None, ""}, kNone}}},
    {"via_span", "layers", "RA", RuleOrigin::HyperRoute,
     {{kNone, Cell{"layers", "via", "", "", RuleFeature::None, ""}, kNone}}},
    {"zone_connection", "solid thermal_reliefs none", "RA", RuleOrigin::Manual, {}},
};

constexpr RuleStage kStages[] = {RuleStage::Placement, RuleStage::Routing, RuleStage::Audit};
constexpr std::string_view kStageLetters = "PRA";

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::vector<std::string> words(std::string_view s, char separator = ' ') {
    std::vector<std::string> out;
    std::istringstream in{std::string(s)};
    for (std::string w; std::getline(in, w, separator);)
        if (!w.empty()) out.push_back(w);
    return out;
}

bool contains(const std::vector<std::string>& list, const std::string& s) {
    return std::find(list.begin(), list.end(), s) != list.end();
}

std::string join(const std::vector<std::string>& list, std::string_view separator) {
    std::string out;
    for (const auto& s : list) {
        if (!out.empty()) out += separator;
        out += s;
    }
    return out;
}

// "a", "a and b" or "a, b and c".
std::string join_and(const std::vector<std::string>& list) {
    if (list.size() < 2) return join(list, "");
    const std::vector<std::string> head(list.begin(), list.end() - 1);
    return join(head, ", ") + " and " + list.back();
}

std::string json_string(std::string_view s) {
    std::string out = "\"";
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += ch;
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
            out += buf;
        } else {
            out += ch;
        }
    }
    return out + "\"";
}

std::string json_list(const std::vector<std::string>& list) {
    std::string out = "[";
    for (std::size_t i = 0; i < list.size(); ++i) out += (i ? ", " : "") + json_string(list[i]);
    return out + "]";
}

const char* feature_text(RuleFeature feature) {
    switch (feature) {
        case RuleFeature::None: return "";
        case RuleFeature::DiffPairStage: return "the differential pair stage of a plan";
        case RuleFeature::Teardrops: return "--add-teardrops";
        case RuleFeature::SurfaceRouting: return "--route-surface";
        case RuleFeature::Channels: return "a channel without coupled_gap_um in the plan";
    }
    return "";
}

std::vector<std::string> constraint_arguments(const std::string& type, const KiCadSExpr& node) {
    std::vector<std::string> out;
    for (std::size_t k = 2; k < node.size(); ++k) {
        const KiCadSExpr& item = node.items[k];
        std::string arg;
        if (item.is_list) arg = lower(item.head());
        else if (type == "min_resolved_spokes") arg = "value";
        else if (type == "assertion") arg = "expression";
        else if (type == "via_span") arg = "layers";
        else arg = lower(item.atom);
        if (!arg.empty() && !contains(out, arg)) out.push_back(arg);
    }
    return out;
}

// The object types that a condition names with `A.Type == '...'` or `B.Type == '...'`.
std::vector<std::string> condition_object_types(std::string_view condition) {
    const std::string text = lower(condition);
    std::vector<std::string> out;
    for (std::size_t at = text.find(".type"); at != std::string::npos; at = text.find(".type", at + 1)) {
        std::size_t k = text.find_first_not_of(' ', at + 5);
        if (k == std::string::npos || text.compare(k, 2, "==") != 0) continue;
        k = text.find_first_not_of(' ', k + 2);
        if (k == std::string::npos || (text[k] != '\'' && text[k] != '"')) continue;
        const std::size_t end = text.find(text[k], k + 1);
        if (end == std::string::npos) continue;
        std::string type = text.substr(k + 1, end - k - 1);
        if (!contains(out, type)) out.push_back(std::move(type));
    }
    return out;
}

bool matches_any(const std::string& pattern, const std::vector<std::string>& types) {
    return std::any_of(types.begin(), types.end(),
                       [&](const std::string& t) { return glob_match(pattern, t); });
}

// The part of an engine message after the rule name and the text of the condition.
std::string condition_message(const std::string& message, const std::string& condition) {
    const std::string mark = "condition \"" + condition + "\": ";
    const auto at = message.find(mark);
    return at == std::string::npos ? message : message.substr(at + mark.size());
}

// The two names that KiCad has for each layer: the name in the file, and the name that it shows.
// The layer table of the board can replace the second name.
using LayerNames = std::vector<std::pair<std::string, std::string>>;

LayerNames kicad_layer_names(const KiCadPcb& board) {
    LayerNames out = {{"F.Cu", ""},
                      {"B.Cu", ""},
                      {"F.Adhes", "F.Adhesive"},
                      {"B.Adhes", "B.Adhesive"},
                      {"F.Paste", ""},
                      {"B.Paste", ""},
                      {"F.SilkS", "F.Silkscreen"},
                      {"B.SilkS", "B.Silkscreen"},
                      {"F.Mask", ""},
                      {"B.Mask", ""},
                      {"Dwgs.User", "User.Drawings"},
                      {"Cmts.User", "User.Comments"},
                      {"Eco1.User", "User.Eco1"},
                      {"Eco2.User", "User.Eco2"},
                      {"Edge.Cuts", ""},
                      {"Margin", ""},
                      {"F.CrtYd", "F.Courtyard"},
                      {"B.CrtYd", "B.Courtyard"},
                      {"F.Fab", ""},
                      {"B.Fab", ""},
                      {"Rescue", ""}};
    for (int i = 1; i <= 62; ++i) out.emplace_back("In" + std::to_string(i) + ".Cu", "");
    for (int i = 1; i <= 45; ++i) out.emplace_back("User." + std::to_string(i), "");
    for (const auto& layer : board.layers) {
        if (layer.user_name.empty()) continue;
        const auto it = std::find_if(out.begin(), out.end(), [&](const auto& n) { return n.first == layer.canonical_name; });
        if (it != out.end()) it->second = layer.user_name;
    }
    return out;
}

// The clauses of one rule with the same name. The rule engine reads the first one. The reader of the gap
// rules and KiCad 10.0.9 read the last one, but KiCad refuses two layer clauses.
struct Clauses {
    const KiCadSExpr* first = nullptr;  // null: the rule has no such clause
    const KiCadSExpr* last = nullptr;

    Clauses(const KiCadSExpr& rule, std::string_view head) {
        const auto all = rule.find_all(head);
        if (all.empty()) return;
        first = all.front();
        last = all.back();
    }
    bool twice() const { return first != last; }
    // No reader uses a clause with a list as its value.
    static bool has_list(const KiCadSExpr* clause) { return clause->size() >= 2 && clause->items[1].is_list; }
    static bool has_text(const KiCadSExpr* clause) { return clause->size() >= 2 && !clause->items[1].is_list; }
    static std::string value(const KiCadSExpr* clause) {
        return clause && has_text(clause) ? std::string(clause->items[1].atom) : std::string();
    }
    // KiCad refuses a file with a list or without a text in a clause.
    bool refused() const { return first && (!has_text(first) || !has_text(last)); }
};

// What KiCad and the rule engine do with the layer clause of one rule.
struct LayerClause {
    std::string error;            // no stage applies the rule: the reason for the rule
    std::string stage_error;      // the same reason for one stage
    bool selects_nothing = false;  // correct, but not for a copper layer of this board
    bool accepted = true;          // KiCad accepts the clause
    std::vector<std::string> kicad_layers{};  // the names in the file of the layers that KiCad selects
};

// The rule parser of KiCad 10.0.9 reads `outer` and `inner` without quotation marks as keywords. It
// compares each other clause, with wildcards, with the two names of each layer. `kicad-cli pcb drc`
// gave the same result for the names in the tests on 2026-12-23.
LayerClause read_layer_clause(const KiCadSExpr& node, const LayerNames& names, const std::vector<std::string>& copper) {
    const std::string clause = Clauses::value(&node);
    std::uint64_t kicad = 0;
    LayerClause out;
    bool accepted = (clause == "outer" || clause == "inner") && !node.items[1].quoted;
    if (accepted) {
        kicad = dru_layer_mask(clause, copper);
    } else {
        for (const auto& [name, shown] : names) {
            if (!glob_match(clause, name, true) && (shown.empty() || !glob_match(clause, shown, true))) continue;
            accepted = true;
            out.kicad_layers.push_back(name);
            const auto at = static_cast<std::size_t>(std::find(copper.begin(), copper.end(), name) - copper.begin());
            if (at < std::min<std::size_t>(copper.size(), 64)) kicad |= std::uint64_t{1} << at;
        }
    }
    out.accepted = accepted;
    out.selects_nothing = accepted && kicad == 0;
    if (!accepted) {
        out.error = "KiCad 10 and this board have no layer with the name '" + clause +
                    "', and KiCad refuses a rule file that contains it";
        out.stage_error = "the layer does not exist";
    }
    return out;
}

struct ParsedCondition {
    std::string error;
    bool can_match = true;       // false: the condition is never true
    bool has_alternative = false;
    bool negated = false;
    std::vector<std::string> object_types;
    bool applied_to_hole_pairs = true;   // no condition, an area, or a comparison of two nets
    bool area_holes = false;
    bool not_applied_to_holes = false;   // a hole_to_hole rule that compares two nets, but has a different term
};

// Use the compiler of the rule engine, so that this report and the stages agree.
ParsedCondition read_condition(const std::string& condition, const KiCadPcb& layers_only) {
    ParsedCondition out;
    if (condition.empty()) return out;
    DruRule rule;
    rule.name = "condition";
    rule.condition = condition;
    DruConstraint constraint;
    constraint.kind = "clearance";
    constraint.min_um = 1.0;
    rule.constraints.push_back(constraint);
    constraint.kind = "hole_to_hole";
    rule.constraints.push_back(constraint);
    DruEngineConfig config;
    config.extra_rules.push_back(std::move(rule));
    const auto engine = DruRuleEngine::compile(layers_only, KiCadDesignRules{}, config);
    out.has_alternative = condition.find("||") != std::string::npos;
    for (std::size_t at = condition.find('!'); at != std::string::npos; at = condition.find('!', at + 1))
        if (at + 1 >= condition.size() || condition[at + 1] != '=') out.negated = true;
    out.object_types = condition_object_types(condition);
    out.area_holes = engine.has_area_hole_rules();
    out.applied_to_hole_pairs = engine.ok() && (engine.net_hole_distances().has_value() || out.area_holes);
    out.not_applied_to_holes =
        engine.ok() && std::any_of(engine.warnings().begin(), engine.warnings().end(), [](const std::string& w) {
            return w.find("hole_to_hole is not applied in full, because its condition compares") != std::string::npos;
        });
    if (!engine.ok()) {
        std::vector<std::string> messages;
        bool only_functions = true;
        for (const auto& e : engine.errors()) {
            std::string m = condition_message(e, condition);
            only_functions = only_functions && m.starts_with("unsupported function");
            if (!contains(messages, m)) messages.push_back(std::move(m));
        }
        out.error = join(messages, "; ");
        // An unknown term with an alternative can still be true: `known || unknown`.
        out.can_match = only_functions && out.has_alternative;
    }
    return out;
}

// The engine checks netless pads. It cannot certify the other unassigned copper.
bool has_unassigned_copper(const KiCadPcb& pcb) {
    auto unassigned = [](const auto& item) { return item.net_id <= 0 && item.net_name.empty(); };
    if (std::any_of(pcb.segments.begin(), pcb.segments.end(), unassigned) ||
        std::any_of(pcb.arcs.begin(), pcb.arcs.end(), unassigned) ||
        std::any_of(pcb.vias.begin(), pcb.vias.end(), unassigned)) return true;
    auto graphic = [](const KiCadSExpr& item) {
        if (!item.is_list || (!item.head().starts_with("gr_") && !item.head().starts_with("fp_"))) return false;
        const auto* layer = item.find("layer");
        if (!layer || layer->size() < 2 || !layer->atom_at(1).ends_with(".Cu")) return false;
        const auto* net = item.find("net");
        return !net || net->size() < 2 || net->atom_at(1).empty() || net->atom_at(1) == "0";
    };
    for (const auto& item : pcb.root.items) {
        if (graphic(item)) return true;
        if (item.is_list && item.head() == "footprint" &&
            std::any_of(item.items.begin(), item.items.end(), graphic)) return true;
    }
    return false;
}

// The reason why the parser of the engine refuses this constraint; empty if it reads it.
std::string constraint_error(std::string_view text, const KiCadSExpr& node) {
    std::vector<std::string> errors;
    const std::string rule =
        "(rule \"r\" " + std::string(text.substr(node.byte_start, node.byte_end - node.byte_start)) + ")";
    parse_dru_rules(rule, nullptr, &errors);
    if (errors.empty()) return {};
    const std::string prefix = "rule 'r': ";
    return errors.front().starts_with(prefix) ? errors.front().substr(prefix.size()) : errors.front();
}

RuleStageResult judge(RuleStage stage, const KiCadRuleSupport* row, const RuleConstraintResult& con,
                      const std::string& error, const ParsedCondition& cond, const LayerClause& layer,
                      const std::vector<std::string>& clauses, bool engine_ignores, bool unassigned,
                      const RuleJob& job) {
    RuleStageResult out;
    out.ignored_arguments = con.arguments;
    if (!row) {
        out.reason = "KiCad 10 has no such rule type";
        return out;
    }
    // Only the direct two-net job verifies the full contract against every custom
    // minimum. Keep the ordinary stage table and its diagnostics unchanged.
    constexpr Cell surface{"", "", "", "", RuleFeature::SurfaceRouting, "min"};
    const RuleStageCell& cell = row->type == "creepage" && stage != RuleStage::Placement &&
                                job.has(RuleFeature::SurfaceRouting) ? surface : row->cell(stage);
    const bool feature_on = cell.feature != RuleFeature::None && job.has(cell.feature);
    if (cell.applied.empty() && cell.feature_applied.empty()) {
        out.reason = "it does not use this type";
        return out;
    }
    if (cell.applied.empty() && !feature_on) {
        out.reason = std::string("only ") + feature_text(cell.feature) + " uses this type";
        return out;
    }
    if (engine_ignores) {  // but KiCad uses the last clause, and applies the rule
        out.reason = "it uses the first severity clause, which is ignore";
        return out;
    }
    if (!cond.can_match) {
        out.reason = "the condition cannot be read";
        return out;
    }
    if (!layer.error.empty()) {
        out.reason = layer.stage_error;
        return out;
    }
    if (!error.empty()) {
        out.reason = "the constraint cannot be read: " + error;
        return out;
    }

    std::vector<std::string> used;
    for (const auto& word : words(cell.applied)) {
        for (const auto& choice : words(word, '|')) {
            if (!contains(con.arguments, choice)) continue;
            used.push_back(choice);
            break;
        }
    }
    if (feature_on)
        for (const auto& word : words(cell.feature_applied))
            if (contains(con.arguments, word)) used.push_back(word);

    const auto documented = words(row->arguments);
    std::vector<std::string> not_used, not_kicad;
    out.ignored_arguments.clear();
    for (const auto& arg : con.arguments) {
        if (contains(used, arg)) continue;
        out.ignored_arguments.push_back(arg);
        (contains(documented, arg) ? not_used : not_kicad).push_back(arg);
    }
    if (used.empty()) {
        if (con.arguments.empty()) out.reason = "the constraint has no value";
        else if (not_used.empty()) out.reason = "KiCad does not use " + join_and(not_kicad) + " for this type";
        else out.reason = "it does not use " + join_and(not_used);
        return out;
    }

    std::vector<std::string> reasons = clauses;
    if (unassigned && row->type == "clearance")
        reasons.emplace_back("it does not fully check tracks, vias or copper graphics without a net");
    if (!not_used.empty()) reasons.push_back("it does not use " + join_and(not_used));
    for (const auto& arg : used)
        if (!contains(documented, arg))
            reasons.push_back("it uses " + arg + ", but KiCad does not use " + arg + " for this type");
    if (!cell.objects.empty()) {
        const auto objects = words(cell.objects), part = words(cell.part_objects);
        for (const auto& type : cond.object_types) {
            if (matches_any(type, objects)) continue;
            if (matches_any(type, part)) {
                reasons.push_back("it compares only some objects of type '" + type + "'");
                continue;
            }
            const std::string reason = "it does not compare objects of type '" + type + "'";
            if (!cond.has_alternative && !cond.negated) {
                out.ignored_arguments = con.arguments;
                out.reason = reason;
                return out;
            }
            reasons.push_back(reason);
        }
    }
    const bool holes = row->type == "hole_to_hole";
    if (holes && cond.not_applied_to_holes)
        reasons.emplace_back("it applies a condition that compares two nets only if the condition has no term for "
                             "a net, a net class, an area or one type of hole");
    else if (holes && !cond.applied_to_hole_pairs)
        reasons.emplace_back("the router cannot apply this hole condition");
    else if (!cell.limit.empty())
        reasons.emplace_back(cell.limit);
    if (!cond.error.empty()) reasons.emplace_back("a part of the condition cannot be read");
    out.state = reasons.empty() ? RuleState::Applied : RuleState::AppliedInPart;
    out.reason = join(reasons, "; ");
    return out;
}

bool is_gap_type(std::string_view type) { return type == "courtyard_clearance" || type == "physical_clearance"; }

// One gap constraint, as the reader of the gap rules uses it on the board of the job.
struct GapConstraint {
    const KiCadPlacementRule* rule = nullptr;  // null: the reader does not know the constraint
    PlacementRuleUse use;
    bool layer_missed = false;  // KiCad uses the layer clause for courtyards, but the reader does not
    bool no_layer = false;      // KiCad and the reader have no layer with this name
    std::vector<std::string> clauses{};  // from clause_reasons()

    bool unknown() const { return use.condition_unknown || use.layer_unknown; }
    bool unclear() const { return !rule || !rule->problem.empty() || unknown() || layer_missed || no_layer || !clauses.empty(); }
};

// The clauses that a reader does not use, or that it reads in a different way than KiCad.
std::vector<std::string> clause_reasons(const Clauses& layer, const Clauses& condition, const Clauses& severity,
                                        bool gap) {
    std::vector<std::string> out;
    const auto add = [&](const Clauses& clauses, const std::string& name) {
        if (!clauses.first) return;
        if (Clauses::has_list(gap ? clauses.last : clauses.first))
            out.push_back("it cannot read the " + name + " clause, and uses the rule without this clause");
        else if (clauses.twice() && name == "layer")
            out.push_back(std::string("it uses only the ") + (gap ? "last" : "first") +
                          " layer clause, but KiCad permits only one");
        else if (!gap && Clauses::value(clauses.first) != Clauses::value(clauses.last))
            out.push_back("it uses only the first " + name + " clause, but KiCad uses the last one");
    };
    add(layer, "layer");
    add(condition, "condition");
    if (!gap) add(severity, "severity");  // the gap reader gives a problem for a severity that it cannot read
    return out;
}

RuleStageResult judge_gap(RuleStage stage, const KiCadRuleSupport& row, const RuleConstraintResult& con,
                          const GapConstraint& gap) {
    RuleStageResult out;
    out.ignored_arguments = con.arguments;
    const RuleStageCell& cell = row.cell(stage);
    if (cell.applied.empty()) {
        out.reason = "it does not use this type";
        return out;
    }
    if (!gap.rule) {
        out.reason = "it reads the name of this type only in lower case";
        return out;
    }
    if (!gap.rule->problem.empty()) {
        out.reason = "the rule cannot be read: " + gap.rule->problem;
        return out;
    }
    if (gap.no_layer) {
        out.reason = "the layer does not exist";
        return out;
    }
    std::vector<std::string> reasons = gap.clauses;
    if (!cell.limit.empty()) reasons.emplace_back(cell.limit);
    if (gap.layer_missed) reasons.emplace_back("it does not read this layer name");
    if (gap.unknown()) {
        std::vector<std::string> parts;
        if (gap.use.condition_unknown) parts.emplace_back("the condition");
        if (gap.use.layer_unknown) parts.emplace_back("the layer clause");
        reasons.push_back("it cannot evaluate " + join_and(parts) + " for each pair of items, " +
                          (stage == RuleStage::Placement ? "and then keeps the largest gap that is possible"
                                                         : "and then gives rule_not_evaluated if the result can change"));
    }
    // The placer keeps a gap also without a result. The audit then checks nothing.
    const bool effect = gap.use.applies || (stage == RuleStage::Placement && gap.unknown());
    if (!effect && !reasons.empty()) {
        if (!gap.unknown() && !gap.layer_missed) {
            if (cell.limit.empty()) reasons.emplace_back("the rule then applies to no two courtyards");
            else reasons.back() += ", and the rule applies to none of them";
        }
        out.reason = join(reasons, "; ");
        return out;
    }
    std::erase_if(out.ignored_arguments, [&](const std::string& arg) { return arg == cell.applied; });
    out.state = reasons.empty() ? RuleState::Applied : RuleState::AppliedInPart;
    out.reason = join(reasons, "; ");
    return out;
}

// Information about a gap constraint that a stage applies.
std::string gap_note(const RuleConstraintResult& con, const GapConstraint& gap) {
    if (gap.unclear()) return {};
    if (!gap.use.applies)
        return con.type == "courtyard_clearance" ? con.type + " applies to no two courtyards of this board" : "";
    if (contains(con.arguments, "min")) return {};
    return con.type + " has no min. As in KiCad, the min of the earlier rules stays, and this rule gives the severity";
}

// The stages that a constraint concerns. `disallow` depends on its items.
std::array<bool, kRuleStageCount> concerned_stages(const KiCadRuleSupport* row,
                                                   const std::vector<std::string>& arguments) {
    std::array<bool, kRuleStageCount> out{true, true, true};
    if (!row) return out;
    for (std::size_t s = 0; s < kRuleStageCount; ++s) out[s] = row->concerns(kStages[s]);
    if (row->type != "disallow") return out;
    out = {false, false, false};
    for (const auto& item : arguments) {
        if (item == "text" || item == "graphic") continue;
        const bool part = item == "pad" || item == "footprint" || item == "hole";
        out[0] = out[0] || part;
        out[1] = out[1] || !part || item == "hole";
        out[2] = true;
    }
    return out;
}

// The text for one constraint, or an empty text if a stage of the job applied it in full.
std::string ignored_text(const RuleConstraintResult& con, const RuleJob& job) {
    std::vector<std::pair<std::string, std::vector<std::string>>> groups;  // text, stages
    for (const RuleStage stage : kStages) {
        const auto s = static_cast<std::size_t>(stage);
        if (!job.runs(stage) || !con.concerns[s]) continue;
        const RuleStageResult& r = con.stages[s];
        if (r.state == RuleState::Applied) return {};
        const std::string text = (r.state == RuleState::Ignored ? " ignored " + con.type
                                                                : " applied " + con.type + " in part") +
                                 ": " + r.reason;
        const auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == text; });
        if (it == groups.end()) groups.push_back({text, {rule_stage_name(stage)}});
        else it->second.emplace_back(rule_stage_name(stage));
    }
    std::vector<std::string> parts;
    for (const auto& [text, stages] : groups) parts.push_back(join_and(stages) + text);
    return join(parts, "; ");
}

std::string counted(const std::map<std::string, int>& counts) {
    std::vector<std::string> out;
    for (const auto& [type, n] : counts) out.push_back(type + " (" + std::to_string(n) + ")");
    return join(out, ", ");
}

void write_messages(KiCadRuleReport& report, const RuleJob& job) {
    if (!report.file_error.empty()) {
        report.ignored.push_back("the rule file cannot be read, and no stage applied its rules: " + report.file_error);
        return;
    }
    std::map<std::string, int> no_copper, other_stage, not_in_kicad;
    for (const auto& rule : report.rules) {
        for (const auto& con : rule.constraints) {
            const KiCadRuleSupport* row = find_kicad_rule_support(con.type);
            if (!row || row->origin == RuleOrigin::HyperRoute) ++not_in_kicad[con.type];
        }
        const std::string head = "rule '" + rule.name + "' (line " + std::to_string(rule.line) + ")";
        std::vector<std::string> parts;
        std::vector<std::string> notes;
        bool in_job = false;  // a constraint that uses nets or copper layers
        if (rule.constraints.empty() && !rule.disabled) {
            in_job = true;
            parts.emplace_back("the rule has no constraint");
        }
        for (const auto& con : rule.constraints) {
            if (rule.disabled && !con.unclear) continue;
            const bool any = std::any_of(con.concerns.begin(), con.concerns.end(), [](bool b) { return b; });
            const bool here = std::any_of(std::begin(kStages), std::end(kStages), [&](RuleStage s) {
                return job.runs(s) && con.concerns[static_cast<std::size_t>(s)];
            });
            if (!any) ++no_copper[con.type];
            else if (!here) ++other_stage[con.type];
            in_job = in_job || (here && !is_gap_type(con.type));
            if (here && !con.note.empty()) notes.push_back(head + ": " + con.note);
            if (auto text = ignored_text(con, job); !text.empty()) parts.push_back(std::move(text));
        }
        if (!parts.empty()) {
            if (!rule.layer_error.empty()) parts.insert(parts.begin(), rule.layer_error);
            if (!rule.condition_error.empty())
                parts.insert(parts.begin(), "the condition cannot be read (" + rule.condition_error + ")");
            report.ignored.push_back(head + ": " + join(parts, "; "));
            continue;
        }
        report.notes.insert(report.notes.end(), notes.begin(), notes.end());
        if (in_job && !rule.disabled) {
            if (rule.matches_no_net) report.notes.push_back(head + ": the condition matches no net of this board");
            if (rule.matches_no_layer)
                report.notes.push_back(head + ": the layer clause '" + rule.layer + "' selects no copper layer of this board");
        }
    }
    if (!no_copper.empty())
        report.notes.push_back("no stage applies these types, which do not concern copper or placement: " +
                               counted(no_copper));
    if (!other_stage.empty())
        report.notes.push_back("these types concern a stage that this job does not run: " + counted(other_stage));
    if (!not_in_kicad.empty())
        report.notes.push_back("KiCad 10 does not have these types and refuses a rule file that contains them: " +
                               counted(not_in_kicad));
}

}  // namespace

const char* rule_stage_name(RuleStage stage) {
    switch (stage) {
        case RuleStage::Placement: return "placement";
        case RuleStage::Routing: return "routing";
        case RuleStage::Audit: return "audit";
    }
    return "unknown";
}

const char* rule_state_name(RuleState state) {
    switch (state) {
        case RuleState::Applied: return "applied";
        case RuleState::AppliedInPart: return "applied_in_part";
        case RuleState::Ignored: return "ignored";
    }
    return "unknown";
}

bool KiCadRuleSupport::concerns(RuleStage stage) const {
    return stages.find(kStageLetters[static_cast<std::size_t>(stage)]) != std::string_view::npos;
}

bool RuleJob::runs(RuleStage stage) const {
    return std::find(stages.begin(), stages.end(), stage) != stages.end();
}

bool RuleJob::has(RuleFeature feature) const {
    return std::find(features.begin(), features.end(), feature) != features.end();
}

std::span<const KiCadRuleSupport> kicad_rule_support_table() { return kTable; }

const KiCadRuleSupport* find_kicad_rule_support(std::string_view type) {
    const auto it = std::find_if(std::begin(kTable), std::end(kTable),
                                 [&](const KiCadRuleSupport& row) { return row.type == type; });
    return it == std::end(kTable) ? nullptr : it;
}

KiCadRuleReport analyze_kicad_rules(std::string_view dru_text, const KiCadPcb& pcb,
                                    const KiCadDesignRules& rules, const RuleJob& job) {
    KiCadRuleReport report;
    for (const RuleStage stage : kStages)
        if (job.runs(stage)) report.job_stages.push_back(stage);
    if (dru_text.find_first_not_of(" \t\r\n") == std::string_view::npos) return report;

    std::vector<KiCadSExpr> forms;
    std::set<std::size_t> without_net;  // rule numbers
    try {
        forms = parse_kicad_sexpr_list(dru_text);
        // This also refuses a rule with a list in place of its name, so that the code below can read each name.
        for (const auto& sel : analyze_rule_coverage(pcb, rules, dru_text).dru_selectors)
            if (!sel.negated && sel.matched_net_count == 0) without_net.insert(sel.rule_index);
    } catch (const std::runtime_error& e) {
        report.file_error = e.what();
        write_messages(report, job);
        return report;
    }

    KiCadPcb layers_only;
    layers_only.layers = pcb.layers;
    std::vector<std::string> copper = pcb.copper_layer_names();
    if (copper.empty()) copper = {"F.Cu", "B.Cu"};  // the same default as the rule engine
    const LayerNames layer_names = kicad_layer_names(pcb);
    const bool unassigned = has_unassigned_copper(pcb);
    std::map<std::string, int> refused_clauses;
    std::vector<std::string> refused_rules;
    // Only the classes of the project and the text have an effect on the reader of the gap rules.
    KiCadDesignRules gap_rules;
    gap_rules.placement_rules = parse_placement_rules(dru_text);
    gap_rules.project_component_classes = rules.project_component_classes;
    gap_rules.sheet_component_classes = rules.sheet_component_classes;
    std::vector<PlacementRuleUses> gap_uses;
    if (!gap_rules.placement_rules.empty())
        gap_uses = placement_rule_uses(extract_placement_board(pcb), gap_rules, job.runs(RuleStage::Placement));
    std::optional<bool> unsupported_pad;
    std::size_t next_gap = 0;
    for (const auto& form : forms) {
        // Assignments are top-level forms. Do not advance the rule index used for net selectors.
        if (form.is_list && form.head() == "assign_component_class") {
            const std::string name = form.size() > 1 && !form.items[1].is_list ? form.atom_at(1) : "";
            report.ignored.push_back("assign_component_class '" + name + "' (line " + std::to_string(form.line) +
                                     "): KiCad 10 refuses this rule file; HyperRoute ignores this assignment");
            continue;
        }
        // The same test as parse_dru_rules(), so that the rule numbers agree.
        if (!form.is_list || form.head() != "rule" || form.size() < 2) continue;
        KiCadRuleResult rule;
        rule.name = form.atom_at(1);
        rule.line = form.line;
        // The report shows the clauses that KiCad uses.
        const Clauses layers(form, "layer"), conditions(form, "condition"), severities(form, "severity");
        rule.layer = Clauses::value(layers.last);
        rule.condition = Clauses::value(conditions.last);
        rule.severity = lower(Clauses::value(severities.last));
        rule.disabled = rule.severity == "ignore";
        const std::string engine_severity = lower(Clauses::value(severities.first));
        // The other note names a layer clause without a text.
        const bool layer_list = layers.first && (Clauses::has_list(layers.first) || Clauses::has_list(layers.last));
        if (layer_list || conditions.refused() || severities.refused() || layers.twice())
            refused_rules.push_back("rule '" + rule.name + "' (line " + std::to_string(rule.line) + ")");
        const ParsedCondition cond = read_condition(Clauses::value(conditions.first), layers_only);
        rule.condition_error = cond.error;
        rule.matches_no_net = without_net.count(report.rules.size()) > 0 && !cond.has_alternative;
        LayerClause layer, gap_layer;  // of the first clause and of the last clause
        if (layers.first && !Clauses::has_list(layers.first)) layer = read_layer_clause(*layers.first, layer_names, copper);
        if (layers.last && !Clauses::has_list(layers.last)) gap_layer = read_layer_clause(*layers.last, layer_names, copper);
        const auto engine_clauses = clause_reasons(layers, conditions, severities, false);
        const auto gap_clauses = clause_reasons(layers, conditions, severities, true);
        rule.layer_error = layer.error;
        rule.matches_no_layer = layer.selects_nothing;
        const auto constraints = form.find_all("constraint");
        // The gap reader takes the type names as they are, and has one entry for each rule with such a type.
        auto gap_type = [](const KiCadSExpr* node) {
            return node->size() >= 2 && !node->items[1].is_list ? std::string(node->items[1].atom) : std::string();
        };
        const bool has_gap = std::any_of(constraints.begin(), constraints.end(),
                                         [&](const auto* node) { return is_gap_type(gap_type(node)); });
        bool gap_uses_layer = false;  // the reader of the gap rules has a result for the layer clause
        const std::size_t gap_index = next_gap;
        if (has_gap) ++next_gap;
        if (has_gap && std::all_of(constraints.begin(), constraints.end(),
                                   [&](const auto* node) { return is_gap_type(gap_type(node)); })) {
            // No constraint of this rule uses the rule engine.
            rule.condition_error.clear();
            rule.layer_error = gap_layer.accepted ? "" : gap_layer.error;
        }
        for (const auto* node : constraints) {
            if (node->size() < 2 || node->items[1].is_list) continue;
            RuleConstraintResult con;
            con.type = lower(node->items[1].atom);
            con.line = node->line;
            con.arguments = constraint_arguments(con.type, *node);
            const KiCadRuleSupport* row = find_kicad_rule_support(con.type);
            con.known = row != nullptr;
            con.concerns = concerned_stages(row, con.arguments);
            if (is_gap_type(con.type)) {
                GapConstraint gap;
                if (is_gap_type(gap_type(node))) {
                    const bool physical = con.type == "physical_clearance";
                    gap.rule = &gap_rules.placement_rules[gap_index];
                    gap.use = physical ? gap_uses[gap_index].physical : gap_uses[gap_index].courtyard;
                    const std::array<const char*, 2> sides = physical ? std::array{"F.CrtYd", "B.CrtYd"} : std::array{"F.Cu", "B.Cu"};
                    for (std::size_t side = 0; side < 2; ++side) {
                        gap.layer_missed = gap.layer_missed ||
                                           (gap.use.layer[side] == false && contains(gap_layer.kicad_layers, sides[side]));
                    }
                    const bool used = gap.use.layer[0] == true || gap.use.layer[1] == true;
                    gap.no_layer = !gap_layer.accepted && gap.use.layer[0] == false && gap.use.layer[1] == false;
                    gap_uses_layer = gap_uses_layer || used;
                }
                gap.clauses = gap_clauses;
                con.unclear = gap.unclear();
                con.note = gap_note(con, gap);
                for (const RuleStage stage : kStages)
                    con.stages[static_cast<std::size_t>(stage)] = judge_gap(stage, *row, con, gap);
                rule.constraints.push_back(std::move(con));
                continue;
            }
            // The rule engine applies a rule that KiCad does not check, or the opposite.
            con.unclear = engine_severity != rule.severity;
            const std::string error = constraint_error(dru_text, *node);
            auto reasons = engine_clauses;
            if (con.type == "hole_to_hole" && cond.area_holes) {
                if (!unsupported_pad) {
                    unsupported_pad = false;
                    for (const auto& fp : pcb.footprints) {
                        const auto pads = fp.top_level_index < pcb.root.items.size()
                            ? pcb.root.items[fp.top_level_index].find_all("pad") : std::vector<const KiCadSExpr*>{};
                        for (std::size_t i = 0; i < fp.pads.size(); ++i)
                            if (fp.pads[i].drill_um > 0 &&
                                !DruRuleEngine::supports_area_pad_hole(fp.pads[i], i < pads.size() ? pads[i] : nullptr))
                                unsupported_pad = true;
                    }
                }
                if (*unsupported_pad)
                    reasons.emplace_back("it cannot check this area rule at a slot or an unsupported pad shape");
            }
            for (const RuleStage stage : kStages)
                con.stages[static_cast<std::size_t>(stage)] =
                    judge(stage, row, con, error, cond, layer, reasons,
                          engine_severity == "ignore" && !rule.disabled, unassigned, job);
            rule.constraints.push_back(std::move(con));
        }
        std::set<const KiCadSExpr*> not_accepted;
        if (!gap_layer.accepted && gap_uses_layer) not_accepted.insert(layers.last);
        for (const auto* l : not_accepted)
            ++refused_clauses[std::string(dru_text.substr(l->byte_start, l->byte_end - l->byte_start))];
        report.rules.push_back(std::move(rule));
    }
    write_messages(report, job);
    if (!refused_clauses.empty())
        report.notes.push_back("KiCad 10 does not accept these layer clauses and refuses a rule file that contains them: " +
                               counted(refused_clauses));
    if (!refused_rules.empty())
        report.notes.push_back("KiCad 10 refuses a rule file that contains two layer clauses in one rule, or a layer, "
                               "condition or severity clause without a text: " +
                               join_and(refused_rules));
    return report;
}

std::string KiCadRuleReport::to_json() const {
    std::vector<std::string> stage_names;
    for (const RuleStage stage : job_stages) stage_names.emplace_back(rule_stage_name(stage));
    std::ostringstream os;
    os << "{\"schema_version\": " << schema_version << ", \"job_stages\": " << json_list(stage_names)
       << ", \"file_error\": " << json_string(file_error) << ", \"rule_count\": " << rules.size()
       << ",\n    \"ignored\": " << json_list(ignored) << ",\n    \"notes\": " << json_list(notes)
       << ",\n    \"rules\": [";
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto& r = rules[i];
        os << (i ? "," : "") << "\n      {\"name\": " << json_string(r.name) << ", \"line\": " << r.line
           << ", \"severity\": " << json_string(r.severity) << ", \"disabled\": " << (r.disabled ? "true" : "false")
           << ", \"condition\": " << json_string(r.condition)
           << ", \"condition_error\": " << json_string(r.condition_error)
           << ", \"matches_no_net\": " << (r.matches_no_net ? "true" : "false")
           << ", \"layer\": " << json_string(r.layer) << ", \"layer_error\": " << json_string(r.layer_error)
           << ", \"matches_no_layer\": " << (r.matches_no_layer ? "true" : "false") << ", \"constraints\": [";
        for (std::size_t k = 0; k < r.constraints.size(); ++k) {
            const auto& c = r.constraints[k];
            os << (k ? "," : "") << "\n        {\"type\": " << json_string(c.type) << ", \"line\": " << c.line
               << ", \"known\": " << (c.known ? "true" : "false") << ", \"arguments\": " << json_list(c.arguments);
            for (const RuleStage stage : kStages) {
                const auto& s = c.stages[static_cast<std::size_t>(stage)];
                os << ", \"" << rule_stage_name(stage) << "\": {\"state\": \"" << rule_state_name(s.state)
                   << "\", \"concerned\": " << (c.concerns[static_cast<std::size_t>(stage)] ? "true" : "false")
                   << ", \"ignored_arguments\": " << json_list(s.ignored_arguments)
                   << ", \"reason\": " << json_string(s.reason) << "}";
            }
            os << "}";
        }
        os << (r.constraints.empty() ? "]}" : "\n      ]}");
    }
    os << (rules.empty() ? "]}" : "\n    ]}");
    return os.str();
}

std::vector<std::string> unknown_kicad_rule_types(std::string_view dru_text) {
    std::vector<std::string> out;
    for (const auto& form : parse_kicad_sexpr_list(dru_text)) {
        if (!form.is_list || form.head() != "rule") continue;
        const std::string name = form.size() > 1 && !form.items[1].is_list ? form.items[1].atom : "<unnamed>";
        for (const auto* con : form.find_all("constraint")) {
            if (con->size() < 2 || con->items[1].is_list) continue;
            const std::string type = lower(con->items[1].atom);
            if (!find_kicad_rule_support(type)) out.push_back(name + ":" + type);
        }
    }
    return out;
}

std::vector<UnreadCustomRule> find_unread_kicad_rules(std::string_view dru_text, const KiCadPcb& pcb,
                                                     const KiCadDesignRules& rules) {
    // Reuse the diagnostics of the support report. Keep one entry per declaration,
    // even for repeated names, several bad terms or several constraints.
    KiCadPcb layers_only;
    layers_only.layers = pcb.layers;
    std::vector<UnreadCustomRule> out;
    auto inspect = [&](const std::string& name, int line, const std::string& condition,
                       const std::string& severity, const auto& constraints) {
        const auto error = lower(severity) == "ignore" ? std::string() : read_condition(condition, layers_only).error;
        std::vector<std::string> types, reasons;
        if (!error.empty()) reasons.push_back("the condition cannot be read (" + error + ")");
        for (const auto& [type, problem] : constraints) {
            const auto* row = find_kicad_rule_support(type);
            if (error.empty() && problem.empty() && row) continue;
            if (!problem.empty()) reasons.push_back(problem);
            if (contains(types, type)) continue;
            types.push_back(type);
            if (!row) {
                reasons.push_back("unknown constraint type '" + type + "'");
            } else {
                const auto& cell = row->cell(RuleStage::Audit);
                if (cell.applied.empty() && cell.feature_applied.empty())
                    reasons.push_back("the audit does not apply " + type);
            }
        }
        if (!reasons.empty()) out.push_back({name, line, join(types, ", "), join(reasons, "; ")});
    };

    using Constraints = std::vector<std::pair<std::string, std::string>>;
    if (dru_text.empty()) {
        // The caller supplied parsed rules only. There are no file positions or rejected bounds.
        for (const auto& rule : rules.custom_rules) {
            Constraints constraints;
            for (const auto& c : rule.constraints) constraints.emplace_back(lower(c.kind), "");
            inspect(rule.name, 0, rule.condition, rule.severity, constraints);
        }
    } else {
        for (const auto& form : parse_kicad_sexpr_list(dru_text)) {
            if (!form.is_list || form.head() != "rule" || form.size() < 2) continue;
            Constraints constraints;
            for (const auto* node : form.find_all("constraint")) {
                if (node->size() < 2 || node->items[1].is_list) continue;
                constraints.emplace_back(lower(node->items[1].atom), constraint_error(dru_text, *node));
            }
            inspect(form.atom_at(1), form.line, Clauses::value(form.find("condition")),
                    Clauses::value(form.find("severity")), constraints);
        }
    }
    return out;
}

std::string format_unread_custom_rule_text(const UnreadCustomRule& rule) {
    std::string head = "rule '" + rule.rule_name + "'";
    if (rule.line > 0 && !rule.constraint_type.empty()) {
        head += " (line " + std::to_string(rule.line) + ", " + rule.constraint_type + ")";
    } else if (rule.line > 0) {
        head += " (line " + std::to_string(rule.line) + ")";
    } else if (!rule.constraint_type.empty()) {
        head += " (" + rule.constraint_type + ")";
    }
    return head + ": " + rule.reason;
}

}  // namespace kr
