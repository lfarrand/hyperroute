// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/placement_rules.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "board_shapes.hpp"
#include "dru_condition.hpp"
#include "kr/board.hpp"
#include "kr/placement_intent.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "kr/sexpr.hpp"

namespace kr {

namespace {

constexpr double kOverlapPermitted = -1.0;

// KiCad needs a unit and rejects "um". It reads an expression such as 0.5mm + 0.4mm, this reader does not.
std::optional<double> read_length_um(std::string_view text) {
    double value = 0.0;
    if (parse_number(text, value)) return value == 0.0 ? std::optional<double>(0.0) : std::nullopt;
    static constexpr std::array<std::pair<std::string_view, double>, 3> kUnits{
        {{"mm", 1000.0}, {"mil", 25.4}, {"in", 25400.0}}};
    for (const auto& [unit, scale] : kUnits) {
        if (!text.ends_with(unit)) continue;
        text.remove_suffix(unit.size());
        while (text.ends_with(' ')) text.remove_suffix(1);
        if (parse_number(text, value) && std::isfinite(value)) return value * scale;
        return std::nullopt;
    }
    return std::nullopt;
}

enum class Tri { False, True, Unknown };

Tri tri(bool v) { return v ? Tri::True : Tri::False; }
Tri tri_not(Tri v) { return v == Tri::Unknown ? v : tri(v == Tri::False); }
Tri tri_and(Tri a, Tri b) {
    if (a == Tri::False || b == Tri::False) return Tri::False;
    return a == Tri::True && b == Tri::True ? Tri::True : Tri::Unknown;
}
Tri tri_or(Tri a, Tri b) { return tri_not(tri_and(tri_not(a), tri_not(b))); }

// KiCad measures a footprint, a line of its courtyard and a line of the board edge.
enum class Form { Footprint, CourtyardLine, BoardEdge };

struct Item {
    const PlacementPart* part = nullptr;  // null for the board edge
    Form form = Form::BoardEdge;
    bool back = false;       // side of the courtyard
    bool other_side = false; // the footprint is on the opposite side

    const char* layer() const {
        if (form == Form::BoardEdge) return "Edge.Cuts";
        if (form == Form::CourtyardLine) return back ? "B.CrtYd" : "F.CrtYd";
        return back != other_side ? "B.Cu" : "F.Cu";
    }
};

Tri layer_is(std::string_view layer, const std::string& pattern) {
    if (glob_match(pattern, std::string(layer))) return Tri::True;
    if (layer.ends_with(".CrtYd") && glob_match(pattern, std::string(layer.substr(0, 2)) + "Courtyard")) {
        return Tri::True;
    }
    // Another name can be a name that the user gave to a layer.
    for (std::string_view known : {"F.", "B.", "In", "Edge.", "User.", "Margin", "Dwgs.", "Cmts.", "Eco"}) {
        if (pattern.starts_with(known)) return Tri::False;
    }
    return Tri::Unknown;
}

struct Operand {
    enum class Kind { Literal, Number, Property, Function, Layer } kind = Kind::Literal;
    std::string text;  // literal text or lower-case name
    std::string arg;
    bool b = false;    // B and not A
};

// One value of an operand. No value and not unknown means that KiCad has no such property for the item.
struct Value {
    std::optional<std::string> text;
    bool unknown = false;
};

std::string lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

struct Node {
    enum class Op { Unknown, Or, And, Not, Equal, NotEqual, Call } op = Op::Unknown;
    Operand lhs, rhs;
    std::vector<Node> children;
};

class ConditionParser {
public:
    explicit ConditionParser(std::string_view text) : tokens_(tokenize_condition(text)) {}

    // A condition that this parser cannot read has no result.
    Node parse() {
        Node node = parse_or(0);
        return ok_ && tokens_[at_].kind == DruToken::Kind::End ? node : Node{};
    }

private:
    using Kind = DruToken::Kind;
    std::vector<DruToken> tokens_;
    std::size_t at_ = 0;
    bool ok_ = true;

    bool take(Kind kind) {
        if (tokens_[at_].kind != kind) return false;
        ++at_;
        return true;
    }
    Node fail() {
        ok_ = false;
        return {};
    }
    Node parse_list(int depth, Kind separator, Node::Op op) {
        Node node{op, {}, {}, {}};
        do {
            node.children.push_back(separator == Kind::Or ? parse_list(depth, Kind::And, Node::Op::And)
                                                          : parse_unary(depth));
        } while (ok_ && take(separator));
        return node;
    }
    Node parse_or(int depth) { return parse_list(depth, Kind::Or, Node::Op::Or); }
    Node parse_unary(int depth) {
        if (depth > 64) return fail();
        if (take(Kind::Not)) return {Node::Op::Not, {}, {}, {parse_unary(depth + 1)}};
        if (take(Kind::LParen)) {
            Node node = parse_or(depth + 1);
            return take(Kind::RParen) ? node : fail();
        }
        Node node;
        if (!parse_operand(node.lhs)) return fail();
        const bool equal = take(Kind::Eq);
        if (equal || take(Kind::Neq)) {
            node.op = equal ? Node::Op::Equal : Node::Op::NotEqual;
            if (!parse_operand(node.rhs)) return fail();
        } else {
            if (node.lhs.kind != Operand::Kind::Function) return fail();
            node.op = Node::Op::Call;
        }
        return node;
    }
    bool parse_operand(Operand& out) {
        const DruToken token = tokens_[at_];
        if (token.kind == Kind::String) {
            out.text = token.text;
            return take(Kind::String);
        }
        if (!take(Kind::Ident)) return false;
        double number = 0.0;
        if (parse_number(token.text, number)) {
            out.kind = Operand::Kind::Number;
            out.text = std::to_string(number);
            return true;
        }
        if (token.text == "L") {
            out.kind = Operand::Kind::Layer;
            return true;
        }
        if (!token.text.starts_with("A.") && !token.text.starts_with("B.")) return false;
        out.b = token.text[0] == 'B';
        out.text = lower(token.text.substr(2));
        out.kind = Operand::Kind::Property;
        if (take(Kind::LParen)) {
            out.kind = Operand::Kind::Function;
            out.arg = tokens_[at_].text;
            return take(Kind::String) && take(Kind::RParen);
        }
        return true;
    }
};

struct Classes {
    const KiCadDesignRules& rules;

    bool dynamic() const { return rules.sheet_component_classes || !rules.project_component_classes.empty(); }
    // The project can add a class to a footprint. The board file does not contain it.
    Tri has(const PlacementPart& part, const std::string& name) const {
        const auto& fixed = part.component_classes;
        const auto& added = rules.project_component_classes;
        if (std::find(fixed.begin(), fixed.end(), name) != fixed.end()) return Tri::True;
        if (rules.sheet_component_classes || std::find(added.begin(), added.end(), name) != added.end()) {
            return Tri::Unknown;
        }
        return Tri::False;
    }
};

Value property(const Item& item, const std::string& name, const Classes& classes) {
    if (name == "layer") return {item.layer(), false};
    if (name == "type") return {item.form == Form::Footprint ? "Footprint" : "Graphic", false};
    if (item.part == nullptr) return {std::nullopt, name != "reference" && name != "componentclass"};
    if (name == "reference") return {item.part->reference, false};
    if (name == "componentclass" && !classes.dynamic()) {
        auto names = item.part->component_classes;
        std::sort(names.begin(), names.end());
        std::string joined;
        for (const auto& n : names) joined += (joined.empty() ? "" : ",") + n;
        return {joined, false};
    }
    if (item.form != Form::Footprint) return {std::nullopt, true};
    if (name == "library_link") return {item.part->footprint, false};
    // A footprint has no net.
    return {std::nullopt, name != "netclass" && name != "netname"};
}

Tri sheet_is(const PlacementPart& part, std::string pattern, bool children) {
    if (pattern.empty()) return Tri::Unknown;
    if (!pattern.ends_with('/')) pattern += '/';
    if (children) pattern += '*';
    return tri(glob_match(pattern, part.sheetname.empty() ? "/" : part.sheetname));
}

Tri call(const Item& item, const Operand& f, const Classes& classes) {
    if (f.text == "existsonlayer") {
        const Tri own = layer_is(item.layer(), f.arg);
        // A footprint exists on each layer of its pads, but not on the courtyard layer.
        if (item.form != Form::Footprint || own != Tri::False) return own;
        return f.arg.ends_with(".CrtYd") || f.arg.ends_with(".Courtyard") ? Tri::False : Tri::Unknown;
    }
    if (item.part == nullptr) {
        return f.text == "hascomponentclass" || f.text == "memberoffootprint" ? Tri::False : Tri::Unknown;
    }
    if (f.text == "hascomponentclass") return classes.has(*item.part, f.arg);
    if (f.text == "memberofsheet") return sheet_is(*item.part, f.arg, false);
    if (f.text == "memberofsheetorchildren") return sheet_is(*item.part, f.arg, true);
    if (f.text == "memberoffootprint") {
        return tri(item.form == Form::CourtyardLine && glob_match(f.arg, item.part->reference));
    }
    if (item.form == Form::Footprint) {
        if (f.text == "hasnetclass") return Tri::False;
        if (f.text == "memberofgroup") {
            const auto& names = item.part->group_names;
            return tri(std::any_of(names.begin(), names.end(),
                                   [&](const auto& n) { return glob_match(f.arg, n); }));
        }
    }
    return Tri::Unknown;
}

struct Query {
    Item a, b;
    std::string_view layer;
};

Tri compare(const Operand& lhs, const Operand& rhs, const Query& q, const Classes& classes) {
    if (lhs.kind == Operand::Kind::Literal && rhs.kind != Operand::Kind::Literal) {
        return compare(rhs, lhs, q, classes);
    }
    const auto layer_of = [&](const Operand& o) -> std::optional<std::string_view> {
        if (o.kind == Operand::Kind::Layer) return q.layer;
        if (o.kind == Operand::Kind::Property && o.text == "layer") return (o.b ? q.b : q.a).layer();
        return std::nullopt;
    };
    if (const auto layer = layer_of(lhs); layer && rhs.kind == Operand::Kind::Literal) {
        return layer_is(*layer, rhs.text);
    }
    const auto value = [&](const Operand& o) -> Value {
        if (const auto layer = layer_of(o)) return {std::string(*layer), false};
        const Item& item = o.b ? q.b : q.a;
        if (o.kind == Operand::Kind::Property) return property(item, o.text, classes);
        if (o.kind != Operand::Kind::Function) return {o.text, false};
        if (o.text != "getfield" || item.part == nullptr || item.form != Form::Footprint) return {std::nullopt, true};
        if (o.arg == "Reference") return {item.part->reference, false};
        if (o.arg == "Value") return {item.part->value, false};
        const auto it = item.part->fields.find(o.arg);
        if (it == item.part->fields.end()) return {std::nullopt, true};
        return {it->second, false};
    };
    const Value l = value(lhs), r = value(rhs);
    if (l.unknown || r.unknown) return Tri::Unknown;
    if (!l.text || !r.text) return Tri::False;
    if (rhs.kind != Operand::Kind::Literal) return tri(lower(*l.text) == lower(*r.text));
    // The order of two classes in the name of a combination is not known.
    if (lhs.text == "componentclass" && l.text->find(',') != std::string::npos &&
        r.text->find(',') != std::string::npos && lower(*l.text) != lower(*r.text)) {
        return Tri::Unknown;
    }
    return tri(glob_match(*r.text, *l.text));
}

// A property that KiCad does not have for the item gives false for == and for !=.
bool undefined(const Operand& o, const Query& q, const Classes& classes) {
    if (o.kind != Operand::Kind::Property) return false;
    const Value v = property(o.b ? q.b : q.a, o.text, classes);
    return !v.unknown && !v.text;
}

Tri evaluate(const Node& node, const Query& q, const Classes& classes) {
    switch (node.op) {
        case Node::Op::Unknown: return Tri::Unknown;
        case Node::Op::Not: return tri_not(evaluate(node.children.front(), q, classes));
        case Node::Op::Call: return call(node.lhs.b ? q.b : q.a, node.lhs, classes);
        case Node::Op::Equal: return compare(node.lhs, node.rhs, q, classes);
        case Node::Op::NotEqual:
            if (undefined(node.lhs, q, classes) || undefined(node.rhs, q, classes)) return Tri::False;
            return tri_not(compare(node.lhs, node.rhs, q, classes));
        case Node::Op::And:
        case Node::Op::Or: break;
    }
    const bool all = node.op == Node::Op::And;
    Tri result = tri(all);
    for (const auto& child : node.children) {
        const Tri next = evaluate(child, q, classes);
        result = all ? tri_and(result, next) : tri_or(result, next);
    }
    return result;
}

// Collect what the conditions can see of one item. Items with the same text have the same limits.
void describe(const Node& node, const Query& q, const Classes& classes, std::string& out) {
    for (const auto& child : node.children) describe(child, q, classes, out);
    const auto add = [&](const Operand& o) {
        if (o.kind != Operand::Kind::Property) return;
        const Value v = property(q.a, o.text, classes);
        out += (v.unknown ? "?" : v.text ? "=" + *v.text : "-") + std::string(1, '\0');
    };
    if (node.op == Node::Op::Call) out += std::to_string(static_cast<int>(call(q.a, node.lhs, classes)));
    if (node.op != Node::Op::Equal && node.op != Node::Op::NotEqual) return;
    if (node.rhs.kind == Operand::Kind::Literal && node.lhs.kind != Operand::Kind::Literal) {
        // Only the result matters for a comparison with a constant.
        out += std::to_string(static_cast<int>(evaluate(node, q, classes)));
        return;
    }
    if (node.lhs.kind == Operand::Kind::Function || node.rhs.kind == Operand::Kind::Function) {
        out += q.a.part->uuid + q.a.part->reference;
    }
    add(node.lhs);
    add(node.rhs);
}

}  // namespace

std::vector<KiCadPlacementRule> parse_placement_rules(std::string_view dru_text) {
    std::vector<KiCadPlacementRule> out;
    for (const auto& form : parse_kicad_sexpr_list(dru_text)) {
        if (!form.is_list || form.head() != "rule" || form.size() < 2) continue;
        KiCadPlacementRule rule;
        rule.name = form.atom_at(1);
        for (std::size_t i = 2; i < form.size(); ++i) {
            const auto& child = form.items[i];
            const std::string head = child.is_list ? child.head() : std::string();
            const std::string text = child.size() >= 2 && !child.items[1].is_list ? child.items[1].atom : "";
            if (head == "layer") {
                rule.layer = text;
                if (child.size() == 1 || (text.empty() && !child.items[1].is_list))
                    rule.problem = "the layer clause has no name";
            } else if (head == "condition") {
                rule.condition = text;
            } else if (head == "severity") {
                rule.severity = text;
                if (text != "error" && text != "warning" && text != "ignore" && text != "exclusion") {
                    rule.problem = "KiCad does not know the severity '" + text + "'";
                }
            } else if (head != "constraint") {
                rule.problem = "KiCad does not know '" + head + "'";
            } else if (text == "courtyard_clearance" || text == "physical_clearance") {
                (text == "courtyard_clearance" ? rule.courtyard : rule.physical) = true;
                auto& limit = text == "courtyard_clearance" ? rule.courtyard_um : rule.physical_um;
                const auto* min = child.find("min");
                if (min == nullptr) continue;  // KiCad keeps the minimum of the previous rule.
                if (min->size() == 2 && !min->items[1].is_list) limit = read_length_um(min->items[1].atom);
                if (min->size() != 2 || !limit) rule.problem = "the value of " + text + " is not a length with a unit";
            }
        }
        if (rule.courtyard || rule.physical) out.push_back(std::move(rule));
    }
    return out;
}

namespace {

// One gap that a rule can need. The first limit of a check is the one without the rules that have no
// result. Each later limit is the one if such a rule applies.
struct Limit {
    double um = 0.0;
    int rule = -1;     // the last rule that applies: it gives the name and the severity
    int unknown = -1;  // the rule without a result that gives this limit
    std::optional<double> min_um{};
};
using Limits = std::vector<Limit>;

struct Evaluator {
    const std::vector<KiCadPlacementRule>& rules;
    Classes classes;
    double edge_half_um;
    std::vector<Node> conditions{};

    Evaluator(const PlacementBoard& board, const KiCadDesignRules& design_rules)
        : rules(design_rules.placement_rules), classes{design_rules}, edge_half_um(0.5 * board.edge_line_width_um) {
        for (const auto& rule : rules) conditions.push_back(ConditionParser(rule.condition).parse());
    }

    // The courtyard on the side of the footprint, or the one on the opposite side.
    static const PlacementCourtyard& courtyard(const PlacementPart& part, bool other_side) {
        return (part.side == PlacementSide::Back) != other_side ? part.back_courtyard : part.front_courtyard;
    }

    bool is_error(const Limit& limit) const {
        return limit.rule < 0 || rules[static_cast<std::size_t>(limit.rule)].severity != "warning";
    }

    Tri condition_match(std::size_t rule, const Query& q) const {
        if (rules[rule].condition.empty()) return Tri::True;
        const Query swapped{q.b, q.a, q.layer};
        return tri_or(evaluate(conditions[rule], q, classes), evaluate(conditions[rule], swapped, classes));
    }

    static Tri layer_match(const KiCadPlacementRule& rule, std::string_view layer, bool physical) {
        if (rule.layer == "outer" || rule.layer == "inner") return physical ? Tri::Unknown : tri(rule.layer == "outer");
        return rule.layer.empty() ? Tri::True : layer_is(layer, rule.layer);
    }

    // What the conditions can see of a part. The placer can move it to the other side with its courtyard.
    std::string describe_part(const PlacementPart& part) const {
        std::string text;
        for (int k = 0; k < 4; ++k) {
            const Item item{&part, (k & 1) ? Form::CourtyardLine : Form::Footprint, (k & 2) != 0, false};
            text += '|';
            for (const auto& node : conditions) describe(node, {item, item, item.layer()}, classes, text);
        }
        return text;
    }

    // A later rule replaces the name and the severity. It replaces the minimum only if it has one.
    void resolve(const Query& q, bool physical, double extra_um, Limits& out) const {
        out.assign(1, {});
        if (!physical) out.front().min_um = 0.0;  // KiCad has a courtyard rule of 0 mm on each board.
        for (std::size_t i = 0; i < rules.size(); ++i) {
            const auto& rule = rules[i];
            if (!rule.problem.empty() || !(physical ? rule.physical : rule.courtyard)) continue;
            const Tri match = tri_and(condition_match(i, q), layer_match(rule, q.layer, physical));
            if (match == Tri::False) continue;
            const auto& value = physical ? rule.physical_um : rule.courtyard_um;
            const std::size_t before = out.size();
            for (std::size_t k = 0; k < before; ++k) {
                Limit next = out[k];
                next.rule = static_cast<int>(i);
                if (value) next.min_um = value;
                if (match == Tri::Unknown) next.unknown = next.rule;
                if (match == Tri::True) out[k] = next;
                else out.push_back(next);
            }
            // Keep the first of the equal limits.
            std::size_t kept = 0;
            for (std::size_t k = 0; k < out.size(); ++k) {
                const auto end = out.begin() + static_cast<std::ptrdiff_t>(kept);
                const Limit next = out[k];
                if (std::none_of(out.begin(), end, [&](const Limit& l) {
                        return l.rule == next.rule && l.min_um == next.min_um;
                    })) out[kept++] = next;
            }
            out.resize(kept);
        }
        for (auto& limit : out) {
            limit.um = kOverlapPermitted;
            const bool ignored = limit.rule >= 0 && rules[static_cast<std::size_t>(limit.rule)].severity == "ignore";
            if (ignored || !limit.min_um) continue;
            if (*limit.min_um > 0.0) limit.um = std::max(0.0, *limit.min_um + extra_um);
            else if (*limit.min_um == 0.0 && !physical) limit.um = 0.0;
        }
    }

    // Call `visit(query, physical, extra_um)` for each check that KiCad does for two courtyards on one side.
    template <class Visit>
    static void pair_queries(const PlacementPart& a, bool other_a, const PlacementPart& b, bool other_b, bool back,
                             const Visit& visit) {
        const auto& cy_a = courtyard(a, other_a);
        const auto& cy_b = courtyard(b, other_b);
        const double slack = kKiCadCourtyardSlackUm;
        const Item fa{&a, Form::Footprint, back, other_a}, fb{&b, Form::Footprint, back, other_b};
        visit(Query{fa, fb, back ? "B.Cu" : "F.Cu"}, false, -2 * slack);
        for (Form form_a : {Form::Footprint, Form::CourtyardLine}) {
            for (Form form_b : {Form::Footprint, Form::CourtyardLine}) {
                const double extra = (form_a == Form::Footprint ? -slack : 0.5 * cy_a.line_width_um) +
                                     (form_b == Form::Footprint ? -slack : 0.5 * cy_b.line_width_um);
                visit(Query{{&a, form_a, back, other_a}, {&b, form_b, back, other_b}, back ? "B.CrtYd" : "F.CrtYd"},
                      true, extra);
            }
        }
    }

    template <class Visit>
    void edge_queries(const PlacementPart& part, bool other_side, bool back, const Visit& visit) const {
        for (Form form : {Form::Footprint, Form::CourtyardLine}) {
            const double extra = edge_half_um + (form == Form::Footprint
                ? -kKiCadCourtyardSlackUm : 0.5 * courtyard(part, other_side).line_width_um);
            visit(Query{{&part, form, back, other_side}, {}, back ? "B.CrtYd" : "F.CrtYd"}, true, extra);
        }
    }

    // Call `check(limits)` for each of these checks.
    template <class Check>
    void pair(const PlacementPart& a, bool other_a, const PlacementPart& b, bool other_b, bool back,
              Limits& limits, const Check& check) const {
        pair_queries(a, other_a, b, other_b, back, [&](const Query& q, bool physical, double extra_um) {
            resolve(q, physical, extra_um, limits);
            check(limits);
        });
    }
    template <class Check>
    void edge(const PlacementPart& part, bool other_side, bool back, Limits& limits, const Check& check) const {
        edge_queries(part, other_side, back, [&](const Query& q, bool physical, double extra_um) {
            resolve(q, physical, extra_um, limits);
            check(limits);
        });
    }
};

// The result of one check in KiCad if this limit applies.
enum class Outcome { Pass, Warning, Error };

void add_hit(std::vector<PlacementRuleHit>& hits, const PlacementRuleHit& hit) {
    const auto same = std::find_if(hits.begin(), hits.end(), [&](const auto& h) { return h.rule == hit.rule; });
    if (same == hits.end()) {
        hits.push_back(hit);
    } else if (hit.evaluated != same->evaluated ? hit.evaluated : hit.limit_um > same->limit_um) {
        *same = hit;  // A rule that the gap breaks is more important than one without a result.
    }
}

}  // namespace

struct PlacementRuleChecker::Impl {
    const PlacementBoard& board;
    Evaluator eval;

    void compare(const Limits& limits, double gap_um, bool overlap, std::vector<PlacementRuleHit>& hits) const {
        const auto outcome = [&](const Limit& limit) {
            const bool broken = overlap ? limit.um >= 0.0 : limit.um > 0.0 && gap_um < limit.um - 1e-3;
            return !broken ? Outcome::Pass : eval.is_error(limit) ? Outcome::Error : Outcome::Warning;
        };
        const Outcome certain = outcome(limits.front());
        bool changes = false;
        for (std::size_t i = 1; i < limits.size(); ++i) {
            if (outcome(limits[i]) == certain) continue;
            changes = true;
            add_hit(hits, {limits[i].unknown, std::max(limits[i].um, limits.front().um), false});
        }
        if (!changes && certain != Outcome::Pass) add_hit(hits, {limits.front().rule, limits.front().um, true});
    }
};

PlacementRuleChecker::PlacementRuleChecker(const PlacementBoard& board, const KiCadDesignRules& rules)
    : impl_(new Impl{board, Evaluator(board, rules)}) {
    double line = 0.0;
    for (const auto& part : board.parts) {
        line = std::max({line, part.front_courtyard.line_width_um, part.back_courtyard.line_width_um});
    }
    for (const auto& rule : rules.placement_rules) {
        reach_um_ = std::max({reach_um_, rule.courtyard_um.value_or(0.0), rule.physical_um.value_or(0.0)});
    }
    if (reach_um_ > 0.0) reach_um_ += line + impl_->eval.edge_half_um;
}
PlacementRuleChecker::~PlacementRuleChecker() = default;

std::vector<PlacementRuleHit> PlacementRuleChecker::pair(std::size_t part_a, std::size_t part_b, bool back,
                                                         double gap_um, bool overlap) const {
    const auto& a = impl_->board.parts[part_a];
    const auto& b = impl_->board.parts[part_b];
    std::vector<PlacementRuleHit> hits;
    Limits limits;
    impl_->eval.pair(a, (a.side == PlacementSide::Back) != back, b, (b.side == PlacementSide::Back) != back, back,
                     limits, [&](const Limits& l) { impl_->compare(l, gap_um, overlap, hits); });
    return hits;
}

std::vector<PlacementRuleHit> PlacementRuleChecker::edge(std::size_t part, bool back, double gap_um) const {
    const auto& p = impl_->board.parts[part];
    std::vector<PlacementRuleHit> hits;
    Limits limits;
    impl_->eval.edge(p, (p.side == PlacementSide::Back) != back, back, limits,
                     [&](const Limits& l) { impl_->compare(l, gap_um, false, hits); });
    return hits;
}

std::shared_ptr<const PlacementRuleTable> PlacementRuleTable::build(const PlacementBoard& board,
                                                                    const KiCadDesignRules& rules) {
    if (rules.placement_rules.empty()) return nullptr;
    auto table = std::make_shared<PlacementRuleTable>();
    table->rules_ = rules.placement_rules;
    const Evaluator eval(board, rules);

    std::map<std::string, int> known;
    std::vector<const PlacementPart*> sample;
    for (const auto& part : board.parts) {
        const auto& cy = Evaluator::courtyard(part, false);
        std::string text = (cy.empty() ? "none" : std::to_string(cy.line_width_um)) + eval.describe_part(part);
        const auto [it, added] = known.emplace(std::move(text), static_cast<int>(sample.size()));
        if (added) sample.push_back(&part);
        table->part_class_.push_back(it->second);
    }

    const std::size_t n = sample.size();
    table->classes_ = n;
    table->class_widest_.assign(n, 0.0);
    std::map<PairGap, std::uint32_t> values;
    Limits limits;
    for (const bool back : {false, true}) {
        const std::size_t side = back ? 1 : 0;
        auto& pairs = table->pairs_[side];
        pairs.resize(n * n);
        for (std::size_t a = 0; a < n; ++a) {
            const bool no_courtyard = Evaluator::courtyard(*sample[a], false).empty();
            // The rules are the same for the two orders of a pair.
            for (std::size_t b = a; b < n; ++b) {
                PairGap gap;
                if (!no_courtyard && !Evaluator::courtyard(*sample[b], false).empty()) {
                    gap = {kOverlapPermitted, -1, true};
                    eval.pair(*sample[a], false, *sample[b], false, back, limits, [&](const Limits& checks) {
                        for (const auto& limit : checks) {
                            if (limit.um > gap.gap_um) {
                                gap.gap_um = limit.um;
                                gap.rule = limit.rule;
                            }
                            if (limit.um >= 0.0 && eval.is_error(limit)) gap.overlap_is_no_error = false;
                        }
                    });
                    if (gap.gap_um > 0.0) gap.gap_um += 2 * kKiCadCourtyardSlackUm;
                }
                const auto [it, added] = values.emplace(gap, static_cast<std::uint32_t>(table->values_.size()));
                if (added) table->values_.push_back(gap);
                pairs[a * n + b] = pairs[b * n + a] = it->second;
                for (const std::size_t c : {a, b}) {
                    table->class_widest_[c] = std::max(table->class_widest_[c], gap.gap_um);
                }
            }
            double edge = 0.0;
            if (!no_courtyard) {
                eval.edge(*sample[a], false, back, limits, [&](const Limits& checks) {
                    for (const auto& limit : checks) edge = std::max(edge, limit.um);
                });
            }
            table->edges_[side].push_back(edge > 0.0 ? edge + kKiCadCourtyardSlackUm : 0.0);
        }
    }
    for (const double gap : table->class_widest_) table->widest_ = std::max(table->widest_, gap);
    return table;
}

std::vector<PlacementRuleUses> placement_rule_uses(const PlacementBoard& board, const KiCadDesignRules& rules,
                                                   bool both_sides) {
    const Evaluator eval(board, rules);
    std::vector<PlacementRuleUses> out(eval.rules.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        for (const bool physical : {false, true}) {
            auto& use = physical ? out[i].physical : out[i].courtyard;
            for (const bool back : {false, true}) {
                const char* layer = physical ? (back ? "B.CrtYd" : "F.CrtYd") : (back ? "B.Cu" : "F.Cu");
                const Tri match = Evaluator::layer_match(eval.rules[i], layer, physical);
                if (match != Tri::Unknown) use.layer[back ? 1 : 0] = match == Tri::True;
            }
        }
    }
    const auto visit = [&](const Query& q, bool physical, double) {
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto& rule = eval.rules[i];
            if (!rule.problem.empty() || !(physical ? rule.physical : rule.courtyard)) continue;
            auto& use = physical ? out[i].physical : out[i].courtyard;
            const Tri condition = eval.condition_match(i, q), layer = Evaluator::layer_match(rule, q.layer, physical);
            if (condition == Tri::False || layer == Tri::False) continue;
            use.condition_unknown = use.condition_unknown || condition == Tri::Unknown;
            use.layer_unknown = use.layer_unknown || layer == Tri::Unknown;
            use.applies = use.applies || (condition == Tri::True && layer == Tri::True);
        }
    };

    // Two parts of each class are sufficient, because the conditions see no difference in one class.
    std::map<std::string, std::size_t> known;
    std::vector<std::vector<const PlacementPart*>> classes;
    for (const auto& part : board.parts) {
        const std::string text = std::to_string(static_cast<int>(part.side)) + (part.front_courtyard.empty() ? "-" : "f") +
                                 (part.back_courtyard.empty() ? "-" : "b") + eval.describe_part(part);
        const auto [it, added] = known.emplace(text, classes.size());
        if (added) classes.emplace_back();
        if (classes[it->second].size() < 2) classes[it->second].push_back(&part);
    }
    // The courtyards of a part on one side of the board: false is the one on the side of the footprint.
    const auto courtyards = [&](const PlacementPart& part, bool back) {
        std::vector<bool> other;
        const bool own_side = (part.side == PlacementSide::Back) == back;
        if ((own_side || both_sides) && !Evaluator::courtyard(part, false).empty()) other.push_back(false);
        if (!own_side && !Evaluator::courtyard(part, true).empty()) other.push_back(true);
        return other;
    };
    const bool has_edge = !board.outlines.empty() || !board.cutouts.empty();
    for (const bool back : {false, true}) {
        for (std::size_t a = 0; a < classes.size(); ++a) {
            const auto& part = *classes[a].front();
            for (const bool other : courtyards(part, back)) {
                if (has_edge) eval.edge_queries(part, other, back, visit);
                for (std::size_t b = a; b < classes.size(); ++b) {
                    if (b == a && classes[a].size() < 2) continue;
                    const auto& next = *classes[b].back();
                    for (const bool other_b : courtyards(next, back))
                        Evaluator::pair_queries(part, other, next, other_b, back, visit);
                }
            }
        }
    }
    return out;
}

std::string RowIntent::problem() const {
    if (datum != "center" && datum != "min_edge" && datum != "max_edge")
        return "datum must be center, min_edge or max_edge";
    if (!std::isfinite(axis_deg) || !std::isfinite(pitch_mm) || pitch_mm <= 0 ||
        !std::isfinite(tolerance_mm) || tolerance_mm < 0)
        return "use a finite axis angle, a positive pitch and a nonnegative tolerance";
    std::set<std::string> refs, vacancies;
    for (const auto& slot : slots) {
        if (slot.reference.empty() == slot.vacancy.empty()) return "each slot requires a part or a vacancy";
        if (!slot.reference.empty() && !refs.insert(slot.reference).second) return "a part occurs twice";
        if (!slot.vacancy.empty() && !vacancies.insert(slot.vacancy).second) return "a vacancy name occurs twice";
    }
    if (refs.empty()) return "the row requires at least one part";
    if (!std::isfinite(norm(target_um(0))) || !std::isfinite(norm(target_um(slots.size() - 1))))
        return "slot coordinates exceed the numeric range";
    return {};
}

namespace {

// Work in the row frame. The endpoints and the circle extrema on the same
// side of the chord as the middle point bound both minor and major arcs.
void add_row_edge(Box& bounds, const detail::BoardEdge& edge) {
    bounds.add(edge.a);
    bounds.add(edge.b);
    if (!edge.mid) return;
    const Vec2 u = *edge.mid - edge.a, v = edge.b - edge.a;
    const double det = 2 * cross(u, v);
    if (det == 0) return;
    const Vec2 center{(dot(u, u) * v.y - dot(v, v) * u.y) / det,
                      (dot(v, v) * u.x - dot(u, u) * v.x) / det};
    const double r = norm(center);
    for (Vec2 d : {Vec2{r, 0}, Vec2{-r, 0}, Vec2{0, r}, Vec2{0, -r}}) {
        const Vec2 p = center + d;
        if (cross(p, v) * det >= 0) bounds.add(edge.a + p);
    }
}

void add_row_curve(Box& bounds, const std::array<Vec2, 4>& p) {
    bounds.add(p.front());
    bounds.add(p.back());
    const auto evaluate = [&](double t) {
        if (!(t > 0 && t < 1)) return;
        const double s = 1 - t;
        bounds.add(p[0] * (s * s * s) + p[1] * (3 * s * s * t) +
                   p[2] * (3 * s * t * t) + p[3] * (t * t * t));
    };
    // Each projected derivative divided by three is a*t*t + 2*b*t + c.
    // Use the product of the roots to avoid cancellation near a linear derivative.
    const auto extrema = [&](double first, double second, double third) {
        const double a = first - 2 * second + third, b = second - first, c = first;
        const double disc = b * b - a * c;
        if (disc < 0) return;
        const double q = -b - std::copysign(std::sqrt(disc), b);
        if (a != 0) evaluate(q / a);
        if (q != 0) evaluate(c / q);
    };
    const Vec2 d0 = p[1] - p[0], d1 = p[2] - p[1], d2 = p[3] - p[2];
    extrema(d0.x, d1.x, d2.x);
    extrema(d0.y, d1.y, d2.y);
}

// Use the original fabrication drawings only for review. The placer keeps
// its existing polygons and chords. KiCad already reflects the back artwork.
Box row_body_bounds(const KiCadPcb& pcb, const KiCadFootprint& part, Vec2 axis, Vec2 target) {
    if (!part.top_level_index || part.top_level_index >= pcb.root.size()) return {};
    const auto project = [&](Vec2 local) {
        const Vec2 p = part.position_um - target + rotate(local, -part.rotation_deg);
        return Vec2{dot(p, axis), cross(axis, p)};
    };
    const auto layer = part.layer == "B.Cu" ? "B.Fab" : "F.Fab";
    Box bounds;
    for (const auto& node : pcb.root.items[part.top_level_index].items) {
        const auto& type = node.head();
        if (type != "fp_line" && type != "fp_rect" && type != "fp_poly" &&
            type != "fp_arc" && type != "fp_circle" && type != "fp_curve") continue;
        using Kind = detail::OutlineShape::Kind;
        const auto shape = detail::read_outline_shape(node, project, layer);
        if (shape.kind == Kind::Curve) {
            add_row_curve(bounds, shape.control);
        } else if (shape.kind == Kind::Circle) {
            bounds.add(Shape::circle(shape.center, shape.radius_um).bbox());
        } else if (shape.kind == Kind::Unsupported) {
            if (!detail::is_old_arc(node)) return {};
            const auto point = [&](const KiCadSExpr& xy) {
                return project({xy.number_at(1) * 1000, xy.number_at(2) * 1000});
            };
            const Vec2 center = point(*node.find("start")), start = point(*node.find("end"));
            const double sweep = node.find("angle")->number_at(1);
            if (std::abs(sweep) >= 360) bounds.add(Shape::circle(center, norm(start - center)).bbox());
            else add_row_edge(bounds, {start, center + rotate(start - center, sweep),
                                       center + rotate(start - center, sweep / 2)});
        } else {
            for (const auto& edge : shape.edges) add_row_edge(bounds, edge);
        }
    }
    return bounds;
}

}  // namespace

std::vector<RowDeviation> measure_placement_rows(const KiCadPcb& pcb,
                                               const std::vector<RowIntent>& rows) {
    if (rows.empty()) return {};
    std::map<std::string, const KiCadFootprint*> parts;
    for (const auto& part : pcb.footprints) {
        for (const auto* key : {&part.reference, &part.uuid}) {
            if (key->empty()) continue;
            auto [it, unique] = parts.emplace(*key, &part);
            if (!unique && it->second != &part) it->second = nullptr;
        }
    }

    std::vector<RowDeviation> result;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const auto invalid = row.problem();
        const Vec2 axis = row.axis();
        std::map<const KiCadFootprint*, std::size_t> uses;
        for (const auto& slot : row.slots) {
            const auto it = parts.find(slot.reference);
            if (it != parts.end() && it->second) ++uses[it->second];
        }
        for (std::size_t j = 0; j < row.slots.size(); ++j) {
            const auto& ref = row.slots[j].reference;
            if (ref.empty()) continue;
            const auto it = parts.find(ref);
            std::string problem = invalid;
            Box bounds;
            if (it == parts.end()) problem = "No part has this reference or UUID";
            else if (!it->second) problem = "More than one part has this reference or UUID";
            else if (uses.at(it->second) > 1) problem = "Two slots select the same part";
            else if (problem.empty()) {
                try {
                    bounds = row_body_bounds(pcb, *it->second, axis, row.target_um(j));
                    if (bounds.x1 - bounds.x0 <= kZeroGap || bounds.y1 - bounds.y0 <= kZeroGap)
                        problem = "The part has no usable fabrication outline";
                } catch (const ParseError& e) {
                    problem = std::string("Invalid fabrication outline: ") + e.what();
                }
            }
            if (!problem.empty()) {
                for (const char* check : {"row_offset", "row_pitch_error"})
                    result.push_back({i, j, check, std::nullopt, problem});
                continue;
            }
            double offset = (bounds.y0 + bounds.y1) / 2;
            if (row.datum == "min_edge") offset = bounds.y0;
            if (row.datum == "max_edge") offset = bounds.y1;
            result.push_back({i, j, "row_offset", offset / 1000, {}});
            result.push_back({i, j, "row_pitch_error", (bounds.x0 + bounds.x1) / 2000, {}});
        }
    }
    return result;
}

bool height_area_applies(const PlacerPart& part, const HeightArea& area) {
    if (part.side != area.side) return false;
    const auto& b = area.box_um;
    return shapes_connect(placer_part_body_world(part), Shape::rect(b.x0, b.y0, b.x1, b.y1));
}

bool height_pose_allowed(const PlacerPart& part, const PartHeights& heights) {
    const auto& height = heights.at(part);
    for (const auto& area : heights.areas) {
        if ((!height.mm || *height.mm > area.max_mm) && height_area_applies(part, area)) return false;
    }
    return true;
}

}  // namespace kr
