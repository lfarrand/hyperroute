// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_dru_rule_author.hpp"

#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>

#ifndef _WIN32
#include <cerrno>
#include <cstdlib>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr::dru_author {

std::string_view kicad_dru_v1_gbnf() {
    // The grammar controls syntax. Board binding, scale, overlap and intent
    // are checked independently even for output from a constrained decoder.
    return R"gbnf(root ::= "(version 1)" nl rule+
priority ::= "# (priority " [1-9] [0-9]{0,8} ")" nl
rule ::= priority? "(rule " q name q nl layer? condition? constraint "  (severity " ("error" | "warning") "))" nl
layer ::= "  (layer " ("outer" | "inner" | q copper q) ")" nl
copper ::= ("F" | "B" | "In" ([1-9] | [12] [0-9] | "30")) ".Cu"
condition ::= "  (condition " q expr q ")" nl
expr ::= term ((" && " term)+ | (" || " term)+)?
term ::= "!"? "(" expr ")" | side "." atom
side ::= "A" | "B"
atom ::= ("NetName" | "NetClass") cmp "'" id "'" | "Layer" cmp "'" copper "'" | ("intersectsCourtyard" | "inDiffPair") "('" id "')"
cmp ::= " == " | " != "
constraint ::= "  (constraint " ("disallow via" | "diff_pair_uncoupled (max " number "mm)" | kind " (min " number "mm)") ")" nl
kind ::= "clearance" | "creepage" | "track_width" | "diff_pair_gap" | "hole_clearance" | "edge_clearance" | "via_diameter"
number ::= [1-9] [0-9]{0,2} ("." [0-9]{1,6})? | "0." [0-9]{0,5} [1-9]
id ::= [a-zA-Z0-9_+./-]+
name ::= [a-zA-Z0-9_+./-] [a-zA-Z0-9_+./ -]*
q ::= "\""
nl ::= "\n"
)gbnf";
}

namespace {
using View = std::string_view;
using Match = std::function<bool(const Object&, const Object*)>;
constexpr View identifiers = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+./-";
constexpr View kinds[] = {"clearance",      "creepage",       "track_width",  "diff_pair_gap",
                          "hole_clearance", "edge_clearance", "via_diameter", "disallow", "diff_pair_uncoupled"};

void require(bool ok, const std::string& question) {
    if (!ok) throw std::invalid_argument(question);
}

struct Reader {
    View rest;

    void space() { rest.remove_prefix(std::min(rest.size(), rest.find_first_not_of(" \t\r\n"))); }

    bool take(View s) {
        space();
        if (!rest.starts_with(s)) return false;
        rest.remove_prefix(s.size());
        return true;
    }

    void need(View s) { require(take(s), "Can you supply the expected token '" + std::string(s) + "'?"); }

    bool done() {
        space();
        return rest.empty();
    }

    std::string word(View chars = identifiers) {
        space();
        auto n = std::min(rest.size(), rest.find_first_not_of(chars));
        require(n != 0, "Which identifier or value should appear here?");
        auto text = rest.substr(0, n);
        rest.remove_prefix(n);
        return std::string(text);
    }

    std::string quoted(char quote = '"') {
        space();
        require(rest.starts_with(quote), "Can you quote the complete name or condition?");
        rest.remove_prefix(1);
        auto n = rest.find(quote);
        require(n != View::npos && n > 0 && rest.find_first_of("\r\n\\") >= n,
                "Can you supply a single nonempty quoted string without escapes?");
        auto text = rest.substr(0, n);
        rest.remove_prefix(n + 1);
        return std::string(text);
    }
};

int integer(View text) {
    int value = 0;
    const bool input_is_unsigned = !text.starts_with('-');
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    require(input_is_unsigned && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() &&
                value >= 0,
            "What nonnegative integer should be used?");
    return value;
}

// Exact decimal conversion avoids rounding a floor down at the nm boundary.
std::int64_t length_nm(View length) {
    auto end = length.find_first_not_of("0123456789.");
    auto digits = length.substr(0, end);
    auto unit = length.substr(digits.size());
    int factor = unit == "mm"    ? 1000000
                 : unit == "um"  ? 1000
                 : unit == "mil" ? 25400
                 : unit == "in"  ? 25400000
                                 : 0;
    require(factor != 0, "Which length in mm, um, mil or in do you mean?");
    auto dot = digits.find('.');
    auto whole = integer(digits.substr(0, dot));
    require(whole < 1000000, "Can you give a smaller dimension?");
    std::int64_t nm = std::int64_t(whole) * factor;
    if (dot != View::npos) {
        auto fraction = digits.substr(dot + 1);
        require(fraction.size() <= 8, "Can you specify at most eight decimal places?");
        std::int64_t scale = 1;
        for ([[maybe_unused]] auto c : fraction) scale *= 10;
        auto part = std::int64_t(integer(fraction)) * factor;
        require(part % scale == 0, "What whole number of nanometres should be used?");
        nm += part / scale;
    }
    require(nm > 0 && nm < 1000000000, "What positive dimension below 1000 mm should be used?");
    return nm;
}

std::string mm(std::int64_t nm) {
    auto result = std::to_string(nm / 1000000);
    if (nm % 1000000) {
        result += "." + std::to_string(1000000 + nm % 1000000).substr(1);
        while (result.back() == '0') result.pop_back();
    }
    return result + "mm";
}

bool differential(View kind) { return kind == "diff_pair_gap" || kind == "diff_pair_uncoupled"; }

bool paired(View kind) { return kind == "clearance" || kind == "creepage" || kind == "hole_clearance"; }

bool outer(View layer) { return layer == "F.Cu" || layer == "B.Cu"; }

bool applicable(const Object& a, View kind) {
    if (a.kind == Kind::Marker) return false;
    if (kind == "track_width" || differential(kind)) return a.kind == Kind::Track;
    if (kind == "via_diameter" || kind == "disallow") return a.kind == Kind::Via;
    return true;
}

bool layer_matches(View filter, View layer) {
    return filter.empty() || filter == layer || (filter == "outer" && outer(layer)) ||
           (filter == "inner" && !outer(layer));
}

bool valid_layer(View layer) {
    if (outer(layer)) return true;
    if (!layer.starts_with("In") || !layer.ends_with(".Cu") || layer.size() < 6 || layer[2] == '0')
        return false;
    int n = integer(layer.substr(2, layer.size() - 5));
    return n >= 1 && n <= 30;
}

// Parse both sides of every operator, including unreachable branches. Never let
// a short-circuit at evaluation time conceal an unresolved selector.
struct Condition : Reader {
    const Board& board;
    bool binary;
    std::string rendered;
    int terms = 0;

    Match atom() {
        auto field = word();
        auto dot = field.find('.');
        auto side = field.substr(0, dot);
        require(dot != std::string::npos && (side == "A" || (binary && (side == "B" || side == "AB"))),
                "Should this selector refer to A or to the second object of a pair?");
        auto key = field.substr(dot + 1);
        if (key == "insideCourtyard") key = "intersectsCourtyard";
        bool call = key == "intersectsCourtyard" || key == "inDiffPair";
        bool ne = false;
        if (call)
            need("(");
        else if (!take("==")) {
            need("!=");
            ne = true;
        }
        auto value = quoted('\'');
        if (call) need(")");
        require(value.find_first_not_of(identifiers) == std::string::npos,
                "Which exact board name do you mean, without patterns or quotes?");
        auto known = [&](auto pred) {
            return std::any_of(board.nets.begin(), board.nets.end(),
                               [&](const auto& net) { return pred(net.second); });
        };
        bool exists = false;
        if (key == "NetName")
            exists = board.nets.contains(value);
        else if (key == "Layer")
            exists = valid_layer(value) && board.layers.contains(value);
        else if (key == "NetClass")
            exists = known([&](const Net& n) { return n.classes.contains(value); });
        else if (key == "intersectsCourtyard")
            exists = board.courtyards.contains(value);
        else if (key == "inDiffPair")
            exists = known([&](const Net& n) { return n.diff_pair == value; });
        require(exists, "Which existing " + key + " should replace '" + value + "'?");
        auto suffix = "." + key + (call ? "('" : ne ? " != '" : " == '") + value + (call ? "')" : "'");
        if (side == "AB") {
            terms += 2; // exported group and its two operands
            require(terms <= 96 && key == "NetClass",
                    "Can you specify A and B separately for this predicate?");
            rendered += "(A" + suffix + " && B" + suffix + ")";
        } else
            rendered += side + suffix;
        auto test = [b = &board, key, value, ne](const Object& o) {
            auto net = b->nets.find(o.net);
            bool yes = key == "NetName" ? o.net == value
                       : key == "Layer" ? o.layer == value
                       : key == "intersectsCourtyard"
                           ? o.courtyards.contains(value)
                           : net != b->nets.end() && (key == "NetClass" ? net->second.classes.contains(value)
                                                                        : net->second.diff_pair == value);
            return yes != ne;
        };
        return [side, test](const Object& a, const Object* b) {
            return side == "A" ? test(a) : b && test(*b) && (side == "B" || test(a));
        };
    }

    Match term() {
        require(++terms <= 96, "Can you simplify this condition to at most 96 terms?");
        bool negate = take("!");
        if (!negate && !take("(")) return atom();
        if (negate) need("(");
        rendered += negate ? "!(" : "(";
        auto sub = expression();
        need(")");
        rendered += ")";
        if (!negate) return sub;
        return [sub](const Object& a, const Object* b) { return !sub(a, b); };
    }

    Match expression() {
        Match left = term();
        // Unparenthesized mixed operators do not have C++ precedence in KiCad.
        // Require grouping, including the operand of unary negation.
        space();
        bool conjunction = rest.starts_with("&&");
        while (take(conjunction ? "&&" : "||")) {
            rendered += conjunction ? " && " : " || ";
            auto right = term();
            left = [l = std::move(left), r = std::move(right), conjunction](const Object& a,
                                                                            const Object* b) {
                return conjunction ? l(a, b) && r(a, b) : l(a, b) || r(a, b);
            };
        }
        require(!rest.starts_with("&&") && !rest.starts_with("||"),
                "Can you group mixed && and || predicates with parentheses?");
        return left;
    }
};

Match prepare(const Board& board, Rule& r) {
    require(!r.name.empty() && r.name.size() <= 128 && r.name.front() != ' ' &&
                r.name.find_first_not_of(std::string(identifiers) + " ") == std::string::npos,
            "Can you use a short rule name without quotes or punctuation?");
    require(std::find(std::begin(kinds), std::end(kinds), r.constraint) != std::end(kinds),
            "Which supported constraint should replace '" + r.constraint + "'?");
    require(r.severity == "warning" || r.severity == "error", "Should severity be warning or error?");
    require(r.layer.empty() || r.layer == "outer" || r.layer == "inner" ||
                (valid_layer(r.layer) && board.layers.contains(r.layer)),
            "Which existing copper layer do you mean?");
    if (r.constraint == "disallow")
        require(r.minimum.empty(), "Do you mean to disallow vias?");
    else
        r.minimum = mm(length_nm(r.minimum));
    if (r.condition.empty()) return [](const Object&, const Object*) { return true; };
    Condition parser{{r.condition}, board, paired(r.constraint), {}};
    auto match = parser.expression();
    require(parser.done(), "Can you remove the unrecognised condition suffix?");
    r.condition = parser.rendered;
    return match;
}

std::vector<Rule> parse(View text, View source_file = {}) {
    require(text.size() <= 65536, "Can you supply a rule deck below 64 KiB?");
    Reader p{text};
    p.need("(");
    require(p.word() == "version" && p.word() == "1", "Can you start with (version 1)?");
    p.need(")");
    std::vector<Rule> rules;
    while (!p.done()) {
        Rule rule;
        Names seen;
        if (p.take("#")) {
            p.need("(");
            require(p.word() == "priority", "Can you use a priority comment?");
            rule.priority = integer(p.word());
            seen.insert("priority");
            p.need(")");
            require(p.rest.starts_with('\n') || p.rest.starts_with("\r\n"),
                    "Can you put the priority comment on its own line?");
        }
        p.space();
        rule.source_file = source_file;
        auto preceding = text.substr(0, text.size() - p.rest.size());
        rule.line = 1 + static_cast<int>(std::count(preceding.begin(), preceding.end(), '\n'));
        p.need("(");
        require(p.word() == "rule", "Which named rule should follow the version?");
        rule.name = p.quoted();
        while (!p.take(")")) {
            p.need("(");
            auto key = p.word();
            require(seen.insert(key).second, "Which single " + key + " do you intend?");
            if (key == "condition")
                rule.condition = p.quoted();
            else if (key == "layer") {
                p.space();
                if (p.rest.starts_with('"')) {
                    rule.layer = p.quoted();
                    require(valid_layer(rule.layer), "Which exact copper layer should be quoted?");
                } else
                    rule.layer = p.word();
            } else if (key == "severity")
                rule.severity = p.word();
            else if (key == "priority")
                rule.priority = integer(p.word());
            else {
                require(key == "constraint", "Can you remove the unsupported clause '" + key + "'?");
                rule.constraint = p.word();
                if (rule.constraint == "disallow") {
                    require(p.word() == "via", "Do you mean disallow via?");
                } else {
                    p.need("(");
                    require(p.word() == (rule.constraint == "diff_pair_uncoupled" ? "max" : "min"), "Check the limit type.");
                    rule.minimum = p.word();
                    p.need(")");
                }
            }
            p.need(")");
        }
        require(seen.contains("constraint"), "Which constraint should this rule enforce?");
        require(rules.size() < 64, "Can you limit this deck to 64 rules?");
        rules.push_back(std::move(rule));
    }
    return rules;
}

std::string emit(const Rule& r) {
    std::string out = "(rule \"" + r.name + "\"\n";
    if (!r.layer.empty()) {
        bool group = r.layer == "outer" || r.layer == "inner";
        out += "  (layer " + (group ? r.layer : "\"" + r.layer + "\"") + ")\n";
    }
    if (!r.condition.empty()) out += "  (condition \"" + r.condition + "\")\n";
    out += "  (constraint " + r.constraint +
           (r.constraint == "disallow" ? " via" :
           (r.constraint == "diff_pair_uncoupled" ? " (max " : " (min ") + r.minimum + ")") + ")\n";
    if (r.priority) out = "# (priority " + std::to_string(r.priority) + ")\n" + out;
    return out + "  (severity " + r.severity + "))\n";
}

bool eligible(const Object& a, const Object* b, View kind) {
    if (!applicable(a, kind)) return false;
    if (!paired(kind)) return true;
    if (!b || b->kind == Kind::Marker || a.layer != b->layer || a.id == b->id ||
        (!a.net.empty() && a.net == b->net))
        return false;
    return kind != "hole_clearance" || a.drilled || b->drilled || a.kind == Kind::Via || b->kind == Kind::Via;
}

bool applies(const Rule& r, const Match& match, const Object& a, const Object* b) {
    return layer_matches(r.layer, a.layer) && eligible(a, b, r.constraint) &&
           (match(a, b) || (b && paired(r.constraint) && match(*b, &a)));
}

void add(Impact& result, const Object& o, bool violation) {
    if (!o.net.empty()) result.affected_nets.insert(o.net);
    result.affected_layers.insert(o.layer);
    auto& ids = o.kind == Kind::Pad     ? result.affected_pads
                : o.kind == Kind::Track ? result.affected_tracks
                : o.kind == Kind::Via   ? result.affected_vias
                                        : result.affected_zones;
    ids.insert(o.id);
    if (violation) result.newly_flagged_drc_items.insert(o.id);
}

std::string lower_ascii(std::string value) {
    for (auto& c : value)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return value;
}

void validate_snapshot(const Board& board) {
    // KiCad compares these names without regard to case. Never bind an exact
    // selector on a snapshot where that would select a second, differently named net.
    std::map<std::string, std::string> spelling;
    auto bind = [&](const std::string& category, const std::string& name) {
        auto [it, inserted] = spelling.emplace(category + lower_ascii(name), name);
        require(inserted || it->second == name, "Can you disambiguate the case of " + name + "?");
    };
    for (const auto& [name, net] : board.nets) {
        bind("net:", name);
        for (const auto& group : net.classes) bind("class:", group);
        if (!net.diff_pair.empty()) bind("pair:", net.diff_pair);
    }
    for (const auto& ref : board.courtyards) bind("courtyard:", ref);
    std::set<std::pair<std::string, std::string>> ids;
    for (const auto& o : board.objects) {
        require(!o.id.empty() && ids.emplace(o.id, o.layer).second,
                "Can you supply unique item and layer ids?");
        if (o.kind == Kind::Marker) continue;
        require(std::includes(board.courtyards.begin(), board.courtyards.end(), o.courtyards.begin(),
                              o.courtyards.end()),
                "Can you refresh courtyard memberships for " + o.id + "?");
        require((o.net.empty() || board.nets.contains(o.net)) && valid_layer(o.layer) &&
                    board.layers.contains(o.layer),
                "Can you refresh net and layer data for " + o.id + "?");
    }
}

Result compile(const Board& board, std::vector<Rule> rules, bool scope_only = false) {
    require(!rules.empty() && rules.size() <= 64, "Which one to 64 rules should be previewed?");
    validate_snapshot(board);
    std::stable_sort(rules.begin(), rules.end(),
                     [](const Rule& a, const Rule& b) { return a.priority < b.priority; });
    Names names;

    struct Candidate {
        Match match;
        std::int64_t minimum;
        bool hit = false;
    };

    std::vector<Candidate> candidates;
    std::string output = "(version 1)\n";
    Names requested;
    for (auto& r : rules) {
        require(r.priority >= 0 && r.priority <= 999999999,
                "Which priority from 0 to 999999999 should apply?");
        require(names.insert(r.name).second, "Can you give each rule a unique name?");
        auto match = prepare(board, r);
        candidates.push_back({std::move(match), r.minimum.empty() ? 0 : length_nm(r.minimum)});
        output += emit(r);
        requested.insert(r.constraint);
    }
    require(output.size() <= 65536, "Can you shorten this rule deck to 64 KiB?");
    std::vector<std::string> diagnostics;
    const auto native = parse_dru_rules(output, &diagnostics, &diagnostics);
    require(diagnostics.empty() && native.size() == rules.size(), "The native parser rejected the rules.");
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto& n = native[i];
        const auto& r = rules[i];
        require(n.name == r.name && n.condition == r.condition && n.layer_filter == r.layer &&
                    n.severity == r.severity && n.constraints.size() == 1 &&
                    n.constraints.front().kind == r.constraint, "The native rule scope changed.");
        const auto& c = n.constraints.front();
        const auto bound = r.constraint == "diff_pair_uncoupled" ? c.max_um : c.min_um;
        require(r.constraint == "disallow" ? c.disallowed_items == std::vector<std::string>{"via"} :
                    bound && std::llround(*bound * 1000) == candidates[i].minimum,
                "The native limit changed.");
    }
    Impact preview;
    // Exhaust the finite set of applicable objects and unordered pairs, including
    // passes. A sparse list of existing violations cannot certify the scope.
    auto check = [&](const std::string& kind, std::size_t i, std::optional<std::size_t> j) {
        const Object& a = board.objects[i];
        const Object* b = j ? &board.objects[*j] : nullptr;
        const Candidate* winner = nullptr;
        const Rule* previous = nullptr;
        for (std::size_t k = 0; k < rules.size(); ++k) {
            const auto& r = rules[k];
            auto& c = candidates[k];
            if (kind != r.constraint || !applies(r, c.match, a, b)) continue;
            c.hit = true;
            require(!previous || r.priority != previous->priority ||
                        (winner->minimum == c.minimum && previous->severity == r.severity),
                    "Which conflicting " + kind + " limit should win for " + a.id + "?");
            winner = &c;
            previous = &r;
        }
        if (!winner) return;
        if (scope_only) {
            add(preview, a, false);
            if (b) add(preview, *b, false);
            return;
        }
        const Measurements* m = &a.checks;
        if (j) {
            auto found = board.distances.find({i, *j});
            require(found != board.distances.end(),
                    "Can you measure " + kind + " between " + a.id + " and " + b->id + "?");
            m = &found->second;
        }
        bool violation = kind == "disallow";
        if (!violation) {
            auto actual = m->actual_nm.find(kind);
            require(actual != m->actual_nm.end(),
                    "Can you supply the measured " + kind + " for " + a.id + "?");
            violation = kind == "diff_pair_uncoupled" ? actual->second > winner->minimum :
                                                        actual->second < winner->minimum;
        }
        violation = violation && !m->already_flagged.contains(kind);
        add(preview, a, violation);
        if (b) add(preview, *b, violation);
    };
    for (const auto& kind : requested) {
        for (std::size_t i = 0; i < board.objects.size(); ++i) {
            const auto& a = board.objects[i];
            if (a.kind == Kind::Marker) continue;
            if (differential(kind) && (a.net.empty() || board.nets.at(a.net).diff_pair.empty()))
                continue;
            if (paired(kind)) {
                for (std::size_t j = i + 1; j < board.objects.size(); ++j) check(kind, i, j);
            } else
                check(kind, i, {});
        }
    }
    for (std::size_t i = 0; i < rules.size(); ++i)
        require(candidates[i].hit, "Which live objects should '" + rules[i].name + "' match?");
    preview.unaffected_net_count = board.nets.size() - preview.affected_nets.size();
    return {scope_only ? AuthorStatus::PendingDrc : AuthorStatus::Verified, {}, std::move(output), std::move(preview)};
}

Result refusal(std::string question) { return {AuthorStatus::Refused, {std::move(question)}, {}, {}}; }

std::vector<Rule> english(View prompt) {
    require(prompt.size() <= 1024 && prompt.find_first_of("\r\n") == View::npos, "Can you provide a shorter single rule request?");
    Reader p{prompt};
    std::vector<std::string> words;
    while (!p.done()) {
        auto token = p.word();
        require(p.rest.empty() || p.rest.front() == ' ' || p.rest.front() == '\t',
                "Can you remove punctuation and give one explicit request?");
        words.push_back(token);
    }
    auto at = [&](std::size_t i) -> const std::string& { return words.at(i); };
    auto literal = [&](std::size_t i, View value) { return lower_ascii(at(i)) == value; };
    auto length = [&](std::size_t i) {
        require(at(i).find_first_not_of("0123456789.") == std::string::npos,
                "What numeric value and separate length unit do you mean?");
        return mm(length_nm(at(i) + at(i + 1)));
    };
    if (words.size() == 10 && literal(2, "board") && literal(3, "edge") && literal(4, "keepout") &&
        literal(5, "for") && literal(6, "net") && literal(8, "on") && valid_layer(at(9)))
        return {{"Edge keepout", "edge_clearance", length(0), "A.NetName == '" + at(7) + "'", at(9)}};
    if (words.size() == 11 && literal(0, "keep") && literal(1, "copper") && literal(4, "away") &&
        literal(5, "from") && literal(6, "board") && literal(7, "edge") && literal(8, "on") &&
        literal(9, "outer") && literal(10, "layers"))
        return {{"Outer copper", "edge_clearance", length(2), {}, "outer"}};
    if (words.size() == 6 && literal(0, "disallow") && literal(1, "vias") && literal(2, "under") &&
        literal(3, "bga") && literal(5, "courtyard"))
        return {{"Courtyard " + at(4), "disallow", {}, "A.intersectsCourtyard('" + at(4) + "')"}};
    const bool coupling = words.size() == 23 && literal(14, "and") && literal(15, "at") &&
                          literal(16, "most") && literal(19, "uncoupled") && literal(20, "length");
    if ((words.size() == 16 || coupling) && literal(1, "ohm") && literal(3, "diff") && literal(4, "pairs") &&
        literal(5, "require") && literal(8, "track") && literal(9, "width") && literal(10, "and") &&
        literal(13, "gap") && literal(words.size() - 2, "on")) {
        require(integer(at(0)) > 0 && valid_layer(words.back()),
                "What impedance and single copper layer do you mean?");
        auto name = at(2) + " " + at(0) + " ohm";
        auto condition = "A.inDiffPair('" + at(2) + "')";
        std::vector<Rule> rules{{name + " width", "track_width", length(6), condition, words.back()},
                                {name + " gap", "diff_pair_gap", length(11), condition, words.back()}};
        if (coupling)
            rules.push_back({name + " coupling", "diff_pair_uncoupled", length(17), condition, words.back()});
        return rules;
    }
    if (words.size() == 9 && ((literal(2, "reinforced") && literal(3, "creepage")) ||
                             (literal(2, "hv") && literal(3, "clearance"))) && literal(4, "between") &&
        literal(6, "and") && literal(8, "nets"))
        return {{literal(3, "creepage") ? "Reinforced creepage" : "HV clearance", lower_ascii(at(3)), length(0),
                 "A.NetName == '" + at(5) + "' && B.NetName == '" + at(7) + "'"}};
    if (words.size() == 8 && (literal(2, "clearance") || literal(2, "creepage")) && literal(3, "between") &&
        literal(5, "and") && literal(7, "nets"))
        return {{"Net separation", literal(2, "clearance") ? "clearance" : "creepage", length(0),
                 "A.NetName == '" + at(4) + "' && B.NetName == '" + at(6) + "'"}};
    if (words.size() == 9 && literal(2, "track") && literal(3, "width") && literal(4, "for") &&
        (literal(5, "netclass") || literal(5, "net")) && literal(7, "on") && valid_layer(at(8)))
        return {{"Track width", "track_width", length(0),
                 std::string(literal(5, "net") ? "A.NetName" : "A.NetClass") + " == '" + at(6) + "'", at(8)}};
    throw std::invalid_argument(
        "Which dimension, unit and exact scope do you mean, e.g. 0.2 mm clearance between A and B nets?");
}
} // namespace

Result author(const Board& board, const std::vector<Rule>& rules) {
    try {
        return compile(board, rules);
    } catch (const std::invalid_argument& e) {
        return refusal(e.what());
    }
}

Result parse_and_preview(const Board& board, View text) {
    try {
        return compile(board, parse(text));
    } catch (const std::invalid_argument& e) {
        return refusal(e.what());
    }
}

Result scope_english(const Board& board, View prompt) {
    try {
        return compile(board, english(prompt), true);
    } catch (const std::exception& e) {
        return refusal(e.what());
    }
}

Result author_english(const Board& board, View prompt, const Generator& generate) {
    try {
        auto intended = compile(board, english(prompt));
        if (generate) {
            auto draft = generate(prompt, kicad_dru_v1_gbnf());
            if (!draft.empty()) {
                auto decoded = parse_and_preview(board, draft);
                require(draft == intended.dru && decoded.dru == intended.dru,
                        "Can you reconcile the generated rule with the requested scope and limits?");
                return decoded;
            }
        }
        return intended;
    } catch (const std::invalid_argument& e) {
        return refusal(e.what());
    } catch (const std::exception&) {
        return refusal("Can you retry with the local generator disabled?");
    }
}

bool verify_zero_unintended_scope_leak(const Board& board, const Result& result, const Names* allowed) {
    if (result.status != AuthorStatus::Verified) return false;
    auto fresh = parse_and_preview(board, result.dru);
    const auto& nets = fresh.preview.affected_nets;
    return fresh.status == AuthorStatus::Verified && fresh.dru == result.dru &&
           fresh.preview == result.preview &&
           (!allowed || std::includes(allowed->begin(), allowed->end(), nets.begin(), nets.end()));
}

Inspector::Inspector(const Board& board, const std::vector<Rule>& active, View deck, View source_file)
    : board_(board), rules_(active) {
    if (!deck.empty()) {
        for (auto& rule : parse(deck, source_file)) rules_.push_back(std::move(rule));
    }
    validate_snapshot(board);
    // Later declarations win within each tier, including ties on priority.
    std::reverse(rules_.begin(), rules_.end());
    std::stable_sort(rules_.begin(), rules_.end(), [](const Rule& a, const Rule& b) {
        return std::tie(a.priority, a.origin) > std::tie(b.priority, b.origin);
    });
    for (auto& rule : rules_) {
        auto original = rule.condition;
        matches_.push_back(prepare(board, rule));
        rule.condition = std::move(original);
    }
}

Explanation Inspector::explain(std::size_t selected, View constraint, const Context& c,
                               std::optional<std::size_t> other) const {
    auto resolve = [&](std::size_t i) -> const Object& {
        const auto& o = board_.objects.at(i);
        if (o.kind != Kind::Marker) return o;
        if (!o.offender || board_.objects.at(*o.offender).kind == Kind::Marker)
            throw std::invalid_argument("Which object triggered this marker?");
        return board_.objects.at(*o.offender);
    };
    const auto& a = resolve(selected);
    const auto* b = other ? &resolve(*other) : nullptr;
    Explanation out;
    const bool unpaired =
        differential(constraint) && (a.net.empty() || board_.nets.at(a.net).diff_pair.empty());
    for (std::size_t i = 0; !unpaired && i < rules_.size(); ++i) {
        const auto& r = rules_[i];
        if (r.constraint != constraint || !applies(r, matches_[i], a, b)) continue;
        if (!out.winner)
            out.winner = r;
        else {
            auto why = r.priority != out.winner->priority ? "lower explicit priority"
                       : r.origin != out.winner->origin   ? "less specific rule tier"
                                                          : "earlier declaration";
            out.overridden.push_back({r, why});
        }
    }
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text.precision(4);
    text << a.id << " " << constraint << " - ";
    if (out.winner) {
        const auto& r = *out.winner;
        text << r.name << " (" << r.severity << ", priority " << r.priority << ") "
             << (r.minimum.empty() ? "no vias" : (r.constraint == "diff_pair_uncoupled" ? "maximum " : "minimum ") + r.minimum);
        if (!r.source_file.empty()) text << " at " << r.source_file << ":" << r.line;
        if (!r.condition.empty()) text << " when " << r.condition;
        for (const auto& loser : out.overridden)
            text << ". Overrides " << loser.rule.name << " (" << loser.reason << ")";
    } else
        text << "No matching rule";

    out.text = text.str();
    append_physics(out, a, c);
    return out;
}

void append_physics(Explanation& out, const Object& a, const Context& c) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text.precision(4);
    auto positive = [](double x) { return x > 0 && std::isfinite(x); };
    const double t = (c.thickness_um == 0 ? c.copper_oz * kCopperOzToUm : c.thickness_um) / 1000;
    if (positive(t) && positive(c.width_mm)) {
        const double area = c.width_mm * t;
        if (c.current_a && std::isfinite(*c.current_a) && positive(area)) {
            double current = std::abs(*c.current_a);
            double j = current / area;
            if (std::isfinite(j)) {
                out.j_a_mm2 = j;
                text << ". J " << j << " A/mm^2";
            }
            const double mil2 = area * 1e6 / (kUmPerMil * kUmPerMil);
            if (mil2 >= 1 && mil2 <= 2000) {
                const double cooling =
                    outer(a.layer) ? kIpc2152DefaultOuterCooling : kIpc2152DefaultInnerCooling;
                const double rise = std::pow(
                    current / (kIpc2152UniversalK * cooling * std::pow(mil2, kIpc2152UniversalAreaExp)),
                    1 / kIpc2152UniversalDeltaTExp);
                if (std::isfinite(rise)) {
                    out.delta_T_c = rise;
                    text << ". IPC-2152 estimated dT " << rise << " C";
                }
            }
        }
        // Edge-coupled surface microstrip estimate. No invented second reference
        // plane for buried striplines. Report nominal values even across a split.
        if (outer(a.layer) && positive(c.dielectric_mm) && c.epsilon_r > 1 && positive(c.epsilon_r)) {
            double z = 87 / std::sqrt(c.epsilon_r + 1.41) *
                       std::log(5.98 * c.dielectric_mm / (0.8 * c.width_mm + t));
            if (positive(z)) {
                out.z0_ohm = z;
                text << ". Nominal Z0 " << z << " ohm";
                if (positive(c.gap_mm)) {
                    out.zdiff_ohm = 2 * z * (1 - 0.48 * std::exp(-0.96 * c.gap_mm / c.dielectric_mm));
                    text << ", Zdiff " << *out.zdiff_ohm << " ohm";
                }
            }
        }
    }
    out.return_path = c.crosses_split ? "Warning: split-plane crossing"
                      : !c.reference_coverage || !(*c.reference_coverage >= 0 && *c.reference_coverage <= 1)
                          ? "unassessed (reference coverage unknown)"
                      : *c.reference_coverage == 1 ? "Continuous reference plane"
                                                   : "Warning: incomplete reference coverage";
    if (!out.z0_ohm) text << ". Z0 unassessed";
    if (!out.zdiff_ohm) text << ". Zdiff unassessed";
    if (!out.j_a_mm2) text << ". J unassessed";
    if (!out.delta_T_c) text << ". dT unassessed";
    text << ". Return path " << out.return_path << ".";
    out.text += text.str();
}

std::optional<std::string> kicad_cli_drc(const Board& board, const Result& result,
                                         const std::string& pcb_path) {
    namespace fs = std::filesystem;
    if (!verify_zero_unintended_scope_leak(board, result) || fs::path(pcb_path).extension() != ".kicad_pcb")
        return {};
#ifndef _WIN32
    std::error_code ec;
    auto temp = fs::temp_directory_path(ec);
    if (ec) return {};
    std::string dir = (temp / "kr-dru-XXXXXX").string();
    if (!mkdtemp(dir.data())) return {};

    struct Cleanup {
        fs::path root;

        ~Cleanup() {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }
    } cleanup{dir};

    auto pcb = cleanup.root / "preview.kicad_pcb";
    auto project = fs::path(pcb_path).replace_extension(".kicad_pro");
    if (!fs::copy_file(pcb_path, pcb, ec) || !fs::copy_file(project, cleanup.root / "preview.kicad_pro", ec))
        return {};
    std::ofstream deck(cleanup.root / "preview.kicad_dru");
    deck << result.dru;
    deck.close();
    if (!deck) return {};
    std::string args[] = {"kicad-cli", "pcb", "drc", "--output", (cleanup.root / "report").string(),
                          pcb.string()};
    char* argv[] = {args[0].data(), args[1].data(), args[2].data(), args[3].data(),
                    args[4].data(), args[5].data(), nullptr};
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv, environ) != 0) return {};
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return {};
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return {};
    std::ifstream report(args[4]);
    std::ostringstream bytes;
    if (!(bytes << report.rdbuf())) return {};
    return bytes.str();
#else
    return {};
#endif
}
} // namespace kr::dru_author
