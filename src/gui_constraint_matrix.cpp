// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_constraint_matrix.hpp"
#include "assembly_csv.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/rule_formula.hpp"
#include "rule_json.hpp"
#include <algorithm>
#include <charconv>
#include <functional>
#include <stdexcept>

namespace kr {
namespace {
using Object = MatrixObject;
using Predicate = std::function<bool(const Object &)>;
const std::vector<std::string> fields = {"width",        "min_width",       "max_width",     "via_drill",
                                         "annular_ring", "diff_pair_width", "diff_pair_gap", "max_skew",
                                         "target_zdiff", "clearance", "via_size", "coupled_length"};
std::string unit(const std::string &field) {
    if (field == "max_skew") return "ps";
    if (field == "target_zdiff") return "ohm";
    if (field == "voltage") return "V";
    return "um";
}
std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
double quantity(const std::string &field, std::string expr) {
    const auto suffix = unit(field);
    if (expr.size() > 4096 || expr.find_first_of("\r\n") != expr.npos)
        throw std::invalid_argument("Use one formula of at most 4096 bytes.");
    if (expr.ends_with("ohm")) expr.replace(expr.size() - 3, 3, "Ohm");
    const auto result = evaluate_rule_formulas("class.limit " + (suffix == "ohm" ? "Ohm" : suffix) + " = " + expr);
    if (!result.ok()) throw std::invalid_argument(result.error);
    const auto value = result.trace.at(0).effective;
    return static_cast<double>(value.numerator) / static_cast<double>(value.denominator);
}

// Do not change literal comparisons into wildcard comparisons on export.
bool safe_selector(const std::string &name) {
    return !name.empty() && name.find_first_of("*?'\\\"") == name.npos &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; });
}
struct Parser {
    std::string_view input;
    const std::vector<BoardRoom> &rooms;
    const DruRuleEngine &engine;
    size_t pos = 0;
    std::string condition = {};
    bool portable = true;
    void spaces() {
        while (pos < input.size() && std::string_view(" \r\n\t").find(input[pos]) != input.npos)
            ++pos;
    }
    [[noreturn]] void error(size_t at, std::string expected, std::string why = "unexpected token") const {
        MatrixDiagnostic d{at, 1, 1, std::move(expected), std::move(why)};
        for (size_t i = 0; i < at; ++i)
            if (input[i] == '\n') {
                ++d.line;
                d.column = 1;
            } else
                ++d.column;
        throw d;
    }
    bool take(std::string_view text) {
        spaces();
        if (!input.substr(pos).starts_with(text)) return false;
        pos += text.size();
        return true;
    }
    void expect(std::string_view text) {
        if (!take(text)) error(pos, std::string(text));
    }
    std::string word() {
        spaces();
        const auto start = pos;
        while (pos < input.size()) {
            char c = input[pos];
            if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '_') break;
            ++pos;
        }
        return lower(std::string(input.substr(start, pos - start)));
    }
    bool keyword(std::string_view text) {
        auto start = pos;
        if (word() == text) return true;
        pos = start;
        return false;
    }
    std::string quoted() {
        spaces();
        if (pos == input.size() || (input[pos] != '"' && input[pos] != '\''))
            error(pos, "quoted string", "string required");
        const auto quote = input[pos++];
        std::string out;
        while (pos < input.size()) {
            auto c = input[pos++];
            if (c == quote) return out;
            if (c == '\\') {
                if (pos == input.size()) break;
                c = input[pos++];
            }
            out += c;
        }
        error(pos, std::string(1, quote), "unterminated string");
    }
    double number(const std::string &field) {
        spaces();
        const auto start = pos;
        double value = 0;
        auto r = std::from_chars(input.data() + pos, input.data() + input.size(), value);
        if (r.ec != std::errc{} || !std::isfinite(value)) error(start, "number", "finite number required");
        pos = static_cast<size_t>(r.ptr - input.data());
        spaces();
        auto at = pos;
        word();
        try {
            return quantity(field, std::string(input.substr(start, pos - start)));
        } catch (const std::invalid_argument &e) {
            error(at, unit(field), e.what());
        }
    }
    void finish() {
        spaces();
        if (pos != input.size()) error(pos, "end of expression");
    }
    Predicate expression(int depth = 0) {
        auto p = conjunction(depth);
        while (keyword("or") || take("||")) {
            condition += " || ";
            auto q = conjunction(depth);
            p = [a = std::move(p), b = std::move(q)](auto &o) { return a(o) || b(o); };
        }
        return p;
    }
    Predicate conjunction(int depth) {
        auto p = term(depth);
        while (keyword("and") || take("&&")) {
            condition += " && ";
            auto q = term(depth);
            p = [a = std::move(p), b = std::move(q)](auto &o) { return a(o) && b(o); };
        }
        return p;
    }
    Predicate term(int depth) {
        spaces();
        if (depth > 64) error(pos, "shallower query");
        if (keyword("not") || take("!")) {
            condition += "!(";
            auto p = term(depth + 1);
            condition += ")";
            return [p = std::move(p)](auto &o) { return !p(o); };
        }
        if (take("(")) {
            condition += "(";
            auto p = expression(depth + 1);
            condition += ")";
            expect(")");
            return p;
        }
        const auto at = pos;
        auto key = word();
        if (key == "ispad" || key == "isvia" || key == "isfootprint") {
            if (take("(")) expect(")");
            if (key == "isfootprint") portable = false;
            condition += key == "ispad" ? "A.Type == 'Pad'" : "A.Type == 'Via'";
            return [kind = key.substr(2)](auto &o) { return lower(o.kind) == kind; };
        }
        std::string op, value;
        if (key == "innetclass" || key == "inroom" || key == "onlayer" || key == "netmatches" ||
            key == "componentclass") {
            expect("(");
            value = quoted();
            expect(")");
            if (key == "netmatches") portable = false;
            if (key == "netmatches") return [value](auto &o) { return glob_match(value, o.net, true); };
            if (key != "componentclass") key.erase(0, 2);
            op = "=";
        } else {
            if (key == "targetzdiff" || key == "zdiff") key = "target_zdiff";
            if (key == "drill") key = "via_drill";
            const bool numeric = key == "voltage" || std::find(fields.begin(), fields.end(), key) != fields.end();
            if (!numeric && key != "netclass" && key != "room" && key != "layer" && key != "net" && key != "pad" &&
                key != "via" && key != "footprint")
                error(at, "property or predicate", "unknown query term");
            for (auto s : {"!=", "<=", ">=", "==", "=", "<", ">"})
                if (take(s)) {
                    op = s;
                    break;
                }
            if (op.empty()) error(pos, "comparison");
            if (numeric) {
                portable = false;
                auto n = number(key);
                return [key, op, n](const Object &o) {
                    auto it = o.measured.find(key);
                    if (it == o.measured.end()) return false;
                    const double v = it->second;
                    if (op == "<") return v < n;
                    if (op == ">") return v > n;
                    if (op == "<=") return v <= n;
                    if (op == ">=") return v >= n;
                    return (v == n) != (op == "!=");
                };
            }
            if (op != "=" && op != "==" && op != "!=")
                error(pos - op.size(), "equality", "ordered comparison requires numbers");
            value = quoted();
        }
        if ((key == "layer" || key == "net" || key == "netclass") && safe_selector(value)) {
            condition += key == "layer" ? "A.Layer" : key == "net" ? "A.NetName" : "A.NetClass";
            condition += (op == "!=" ? " != '" : " == '") + value + "'";
        } else portable = false;
        auto match = [key, value, areas = &rooms, rules = &engine](const Object &o) {
            if (key == "room") {
                for (auto &room : *areas)
                    if (room.name == value) return o.arc ? room.contains(*o.arc) : room.contains(o.geometry);
                return false;
            }
            if (key == "netclass") {
                const auto net = rules->net_index(o.net);
                if (net < 0) return false;
                auto &classes = rules->net_classes_for(net);
                return std::find(classes.begin(), classes.end(), value) != classes.end();
            }
            if (key == "componentclass") return o.component_class == value;
            if (key == "layer") return o.layer == value;
            if (key == "footprint") return o.footprint == value;
            if (key == "via") return lower(o.kind) == "via" && o.id == value;
            if (key == "pad") return lower(o.kind) == "pad" && o.pad == value;
            return o.net == value;
        };
        return [match, negate = op == "!="](auto &o) { return match(o) != negate; };
    }
    Predicate parse() {
        if (input.size() > 4096) error(4096, "shorter query");
        auto p = expression();
        finish();
        return p;
    }
};

WorkbookCell canonical_cell(WorkbookCell c) {
    if (!c.other.empty() && c.row > c.other) std::swap(c.row, c.other);
    return c;
}
std::string quote_cell(const std::string &s) {
    std::string out = "\"";
    for (char c : s) {
        out += c;
        if (c == '"') out += c;
    }
    return out + '"';
}
void delimiter_check(char d) {
    if (d != ',' && d != '\t') throw std::invalid_argument("expected CSV or TSV");
}
double gap(const Object &a, const Object &b) {
    if (a.arc && b.arc) return a.arc->arc_distance_um(*b.arc) - (a.arc->width_um + b.arc->width_um) / 2;
    if (a.arc) return a.arc->distance_to_shape_um(b.geometry) - a.arc->width_um / 2;
    if (b.arc) return gap(b, a);
    return dist_shape_shape(a.geometry, b.geometry);
}
} // namespace

struct GuiConstraintMatrix::State {
    struct Setting {
        double value;
        bool waiver;
        std::string literal;
    };
    struct Rule {
        MatrixRule source;
        double value;
        std::set<std::pair<std::string, std::string>> matches;
    };
    std::shared_ptr<const ConstraintWorkbook> book;
    std::map<WorkbookCell, Setting> cells;
    std::map<std::string, Rule> rules;
    std::set<MatrixViolation> drc;
    std::set<std::string> markers;
};

GuiConstraintMatrix::GuiConstraintMatrix(KiCadPcb board, KiCadDesignRules rules, DruEngineConfig config,
                                         std::vector<BoardRoom> rooms, std::vector<Object> extra,
                                         std::map<std::string, double> floors)
    : rooms_(std::move(rooms)), floors_(std::move(floors)), original_deck_(config.raw_dru_text) {
    std::set<std::string> names;
    for (auto &room : rooms_) {
        if (!names.insert(room.name).second) throw std::invalid_argument("duplicate room");
        config.extra_rule_areas.push_back(room.rule_area());
    }
    for (auto &[key, v] : floors_)
        if (std::find(fields.begin(), fields.end(), key) == fields.end() || !std::isfinite(v) || v < 0)
            throw std::invalid_argument("invalid floor " + key);
    classes_.insert("Default");
    for (auto &nc : rules.net_classes)
        classes_.insert(nc.name);
    for (auto &o : extra)
        if (!o.net.empty() && !board.find_net(o.net)) board.nets.push_back({-1, o.net});
    using F = CSetField;
    std::map<F, double> set_floors;
    const auto floor = [&](const std::string &key) { return floors_.contains(key) ? floors_.at(key) : 0.; };
    for (auto f : {F::MinWidthUm, F::PreferredWidthUm, F::MaxWidthUm, F::DiffWidthUm, F::NeckWidthUm})
        set_floors[f] = std::max(floor("width"), floor("min_width"));
    set_floors[F::MaxWidthUm] = std::max(set_floors[F::MaxWidthUm], floor("max_width"));
    set_floors[F::DiffWidthUm] = std::max(set_floors[F::DiffWidthUm], floor("diff_pair_width"));
    for (auto f : {F::DiffGapUm, F::NeckGapUm, F::LineUm, F::PadUm, F::ViaUm, F::ShapeUm,
                   F::PadToPadUm, F::CopperToEdgeUm, F::ClassClearanceUm})
        set_floors[f] = floor("clearance");
    set_floors[F::DiffGapUm] = std::max(set_floors[F::DiffGapUm], floor("diff_pair_gap"));
    set_floors[F::MaxSkewPs] = floor("max_skew");
    set_floors[F::DiffImpedanceOhm] = floor("target_zdiff");
    auto book = std::make_shared<ConstraintWorkbook>(board, rules, config, std::map<WorkbookCell, double>{}, set_floors);
    live_ = std::make_shared<State>(State{book, {}, {}, {}, {}});
    auto &engine = workbook().engine();
    const auto native = rules.board_rules;
    auto fab = engine.active_fab_floor();
    auto protect = [&](std::string key, double floor) { floors_[key] = std::max(floors_[key], floor); };
    protect("clearance", std::max(fab.min_clearance_um, native.min_clearance_um.value_or(0)));
    protect("width", std::max(fab.min_track_width_um, native.min_track_width_um.value_or(0)));
    if (floors_.contains("min_width")) protect("width", floors_.at("min_width"));
    protect("via_drill", std::max(fab.min_via_drill_um, native.min_via_drill_um.value_or(0)));
    protect("annular_ring", native.min_via_annular_width_um.value_or(0));
    if (std::any_of(board.vias.begin(), board.vias.end(), [](const auto &v) { return v.via_type == "micro"; })) {
        protect("via_drill", native.min_microvia_drill_um.value_or(0));
        protect("via_size", native.min_microvia_diameter_um.value_or(0));
    }
    protect("via_size", std::max({fab.min_via_diameter_um, native.min_via_diameter_um.value_or(0),
                                  floors_.at("via_drill") + 2 * floors_.at("annular_ring")}));
    for (auto key : {"min_width", "max_width", "diff_pair_width"})
        protect(key, floors_.at("width"));
    protect("diff_pair_gap", floors_.at("clearance"));
    auto inventory = std::make_shared<Objects>();
    // Use the byte position for old boards that have no item UUIDs.
    const auto key = [](const auto &item) {
        return item.uuid.empty() && item.byte_start ? "@" + std::to_string(item.byte_start) : item.uuid;
    };
    auto add = [&](Object o, std::vector<std::string> layers = {}) {
        if (o.id.empty()) o.id = o.kind + "#" + std::to_string(primary_layer_.size());
        if (layers.empty()) layers.push_back(o.layer);
        if (std::find(layers.begin(), layers.end(), "*.Cu") != layers.end()) {
            layers.clear();
            for (int i = 0; i < engine.num_layers(); ++i)
                layers.push_back(engine.layer_name(i));
        }
        if (layers.empty() || !primary_layer_.emplace(o.id, layers.front()).second)
            throw std::invalid_argument("empty layer list or duplicate object id " + o.id);
        for (auto &l : layers) {
            o.layer = l;
            inventory->emplace(std::pair{o.id, l}, o);
        }
    };
    for (auto &o : extra)
        add(o);
    for (auto &fp : board.footprints) {
        Object f{key(fp), "", fp.layer, "footprint", fp.reference};
        f.geometry = Shape::circle(fp.position_um, 0);
        add(f);
        for (auto &p : fp.pads) {
            Object o{key(p), p.net_name,   p.copper_layers.empty() ? fp.layer : p.copper_layers.front(),
                     "pad",  fp.reference, p.pad_number};
            o.geometry = p.copper_shape_world();
            pad_reach_ = std::max(pad_reach_, p.effective_clearance_um(fp).value_or(0));
            add(o, p.copper_layers);
        }
    }
    auto track = [&](const KiCadSegment &t) {
        Object o{key(t), t.net_name, t.layer, "track"};
        o.geometry = Shape::capsule(t.start_um, t.end_um, t.width_um / 2);
        o.measured["width"] = t.width_um;
        return o;
    };
    for (auto &t : board.segments)
        add(track(t));
    for (auto &a : board.arcs) {
        auto o = track(a);
        o.arc = a;
        add(o);
    }
    for (auto &v : board.vias) {
        Object o{key(v), v.net_name, v.start_layer, "via"};
        o.geometry = Shape::circle(v.position_um, v.size_um / 2);
        o.measured = {{"via_size", v.size_um}, {"via_drill", v.drill_um}, {"annular_ring", (v.size_um - v.drill_um) / 2}};
        auto span = v.span_layers;
        if (span.empty()) {
            const int first = engine.layer_index(v.start_layer), last = engine.layer_index(v.end_layer);
            if (first >= 0 && last >= 0)
                for (int i = std::min(first, last); i <= std::max(first, last); ++i)
                    span.push_back(engine.layer_name(i));
        }
        add(o, span);
    }
    for (auto &z : board.zones)
        if (!z.is_keepout && !z.layers.empty()) {
            Object o{key(z), z.net_name, z.layers.front(), "zone"};
            o.geometry = z.area();
            add(o, z.layers);
        }
    auto pairs = read_pair_intents_from_pcb(board);
    const auto inferred = discover_diff_pairs_by_name(board);
    pairs.insert(pairs.end(), inferred.begin(), inferred.end());
    std::map<std::string, std::vector<Object *>> legs;
    for (auto &[entry_key, o] : *inventory)
        if (o.kind == "track" && o.measured.contains("width")) legs[o.net].push_back(&o);
    std::set<std::string> seen;
    for (auto pair : pairs) {
        if (seen.contains(pair.net_p) || seen.contains(pair.net_n)) continue;
        seen.insert(pair.net_p);
        seen.insert(pair.net_n);
        std::optional<DiffPairInspectReport> report;
        if (resolve_pair_endpoints(board, pair)) report = inspect_diff_pair(board, pair, &rules);
        for (const auto &net : {pair.net_p, pair.net_n})
            for (auto *o : legs[net]) {
                o->measured["diff_pair_width"] = o->measured.at("width");
                if (!report || !report->leg_p.complete || !report->leg_n.complete) continue;
                o->measured["coupled_length"] = std::min(report->leg_p.coupled_length_um, report->leg_n.coupled_length_um);
                if (report->end_to_end_abs_delay_skew_ps) o->measured["max_skew"] = *report->end_to_end_abs_delay_skew_ps;
            }
        for (auto *a : legs[pair.net_p])
            for (auto *b : legs[pair.net_n]) {
                if (a->layer != b->layer) continue;
                const double distance = gap(*a, *b);
                for (auto *o : {a, b}) {
                    auto [it, first] = o->measured.emplace("diff_pair_gap", distance);
                    if (!first) it->second = std::min(it->second, distance);
                }
            }
    }
    objects_ = std::move(inventory);
    for (auto &room : rooms_)
        for (auto &[field, value] : room.overrides) {
            std::string scope = "InRoom('";
            for (char c : room.name) {
                if (c == '\\' || c == '\'') scope += '\\';
                scope += c;
            }
            auto p = preview_rule({"room." + room.name + "." + field, scope + "')", field, value});
            if (!p.ok()) throw std::invalid_argument(p.error->message);
            live_ = p.next_;
        }
}
const ConstraintWorkbook &GuiConstraintMatrix::workbook() const { return *live_->book; }

MatrixMatches GuiConstraintMatrix::highlight(std::string_view expression) const {
    return workbook().engine().match_objects(expression, rooms_, objects());
}

MatrixMatches DruRuleEngine::match_objects(std::string_view expression, const std::vector<BoardRoom> &rooms,
    const std::map<std::pair<std::string, std::string>, MatrixObject> &objects) const {
    MatrixMatches result;
    try {
        Parser parser{expression, rooms, *this};
        auto matches = parser.parse();
        if (parser.portable) result.condition = parser.condition;
        for (auto &[id, o] : objects)
            if (matches(o)) {
                result.ids.insert(o.id);
                result.instances.insert(id);
                if (o.kind == "footprint") result.references.insert(o.footprint);
                else if (o.kind == "pad") result.pins.emplace(o.footprint, o.pad);
                else if (!o.net.empty()) result.nets.insert(o.net);
            }
    } catch (const MatrixDiagnostic &d) {
        result.error = d;
    }
    return result;
}

MatrixTrace GuiConstraintMatrix::resolve(const State &state, const std::string &field, const Object &a,
                                         const Object *b) const {
    MatrixTrace trace;
    const auto &engine = state.book->engine();
    const int net = engine.net_index(a.net), layer = engine.layer_index(a.layer);
    auto type = [](const Object &o) {
        if (o.kind == "pad") return DruItemType::Pad;
        if (o.kind == "via") return DruItemType::Via;
        if (o.kind == "zone") return DruItemType::Zone;
        return DruItemType::Track;
    };
    if (net >= 0 && layer >= 0) {
        if (field == "clearance") {
            ClearanceQuery q;
            q.net_a = net;
            q.net_b = b ? engine.net_index(b->net) : net;
            q.layer_idx = layer;
            q.single_net = !b;
            q.type_a = type(a);
            q.point_um = a.geometry.a;
            if (a.geometry.kind == Shape::Kind::Capsule) q.segment_um = std::pair{a.geometry.a, a.geometry.b};
            q.footprint_ref_a = a.footprint;
            q.pad_uuid_a = a.id;
            if (b) {
                q.type_b = type(*b);
                q.point_b_um = b->geometry.a;
                if (b->geometry.kind == Shape::Kind::Capsule) q.segment_b_um = std::pair{b->geometry.a, b->geometry.b};
                q.footprint_ref_b = b->footprint;
                q.pad_uuid_b = b->id;
            }
            trace.native = engine.explain_rule(q);
        } else if (field == "width")
            trace.native = engine.explain_rule(WidthQuery{net, layer, type(a), a.geometry.a, {}});
        else if (field == "via_size")
            trace.native = engine.explain_via_diameter(net, layer, layer, a.geometry.a);
        if (trace.native) {
            trace.value = trace.native->effective.effective_um;
            trace.winner = trace.native->effective.source_name;
        } else if (field == "diff_pair_gap" || field == "max_skew") {
            auto limit = state.book->limit(a.net, a.layer, field);
            trace.value = limit.value;
            trace.winner = limit.winner;
        } else {
            for (auto &scope : {a.layer, std::string{}}) {
                for (auto &nc : engine.net_classes_for(net)) {
                    WorkbookCell cell{nc, field, {}, scope};
                    auto it = state.cells.find(cell);
                    if (it != state.cells.end()) {
                        trace.value = it->second.value;
                        trace.winner = ConstraintWorkbook::reference(cell);
                        break;
                    }
                }
                if (trace.value) break;
            }
        }
    }
    const auto &sets = state.book->net_sets();
    if (auto it = sets.find(a.net); it != sets.end()) {
        using F = CSetField;
        static const std::map<std::string, F> keys{{"min_width", F::MinWidthUm}, {"max_width", F::MaxWidthUm},
                                                  {"target_zdiff", F::DiffImpedanceOhm}, {"diff_pair_width", F::DiffWidthUm}};
        if (keys.contains(field) && it->second.contains(keys.at(field))) {
            const auto &cell = it->second.at(keys.at(field));
            trace.value = std::get<double>(cell.effective);
            trace.winner = cell.overridden ? "local" : cell.source;
        }
    }
    if (trace.value) trace.decisions.emplace_back(trace.winner, "base");
    const State::Rule *winner = nullptr;
    for (auto &[id, rule] : state.rules) {
        if (rule.source.field != field) continue;
        if (!rule.matches.contains({a.id, a.layer}) && !(b && rule.matches.contains({b->id, b->layer}))) {
            trace.decisions.emplace_back(id, "scope mismatch");
            continue;
        }
        if (!winner || rule.source.priority > winner->source.priority) winner = &rule;
    }
    if (winner) {
        trace.winner = winner->source.id;
        trace.value = winner->value;
        for (auto &[id, rule] : state.rules)
            if (rule.source.field == field &&
                (rule.matches.contains({a.id, a.layer}) || (b && rule.matches.contains({b->id, b->layer}))))
                trace.decisions.emplace_back(id, &rule == winner ? "highest priority, then first id" : "shadowed");
    }
    if (auto it = floors_.find(field); it != floors_.end() && it->second > trace.value.value_or(0) &&
                                       field != "max_width" && !(winner && winner->source.verified_waiver)) {
        bool waived = false;
        for (auto &[cell, value] : state.cells)
            if (value.waiver && cell.field == field && trace.value == value.value &&
                (trace.winner == ConstraintWorkbook::reference(cell) ||
                 (cell.layer.empty() && cell.other.empty() && trace.winner == "net_class:" + cell.row)))
                waived = true;
        if (!waived) {
            trace.value = it->second;
            trace.winner = "fabrication";
            trace.decisions.emplace_back(trace.winner, "hard minimum");
        }
    }
    return trace;
}
MatrixTrace GuiConstraintMatrix::explain(std::string field, std::string a, std::string b, std::string layer) const {
    if (layer.empty()) {
        layer = primary_layer_.at(a);
        if (!b.empty() && !objects().contains({b, layer})) {
            for (auto it = objects().lower_bound({a, {}}); it != objects().end() && it->first.first == a; ++it)
                if (objects().contains({b, it->second.layer})) {
                    layer = it->second.layer;
                    break;
                }
        }
    }
    return resolve(*live_, field, objects().at({a, layer}), b.empty() ? nullptr : &objects().at({b, layer}));
}

GuiConstraintMatrix::Preview GuiConstraintMatrix::stage(const std::vector<WorkbookEdit> &edits, bool waived,
                                                        std::optional<MatrixRule> query, const CSetDocument *sets) const {
    Preview p;
    try {
        auto next = std::make_shared<State>(*live_);
        auto &engine = workbook().engine();
        auto parse = [&](const std::string &field, const std::string &expr, bool waiver) {
            if (std::find(fields.begin(), fields.end(), field) == fields.end())
                throw std::invalid_argument("unknown field " + field);
            const double n = quantity(field, expr);
            if (floors_.contains(field) && n < floors_.at(field) && !waiver)
                throw MatrixDiagnostic{0, 1, 1, field + " >= " + std::to_string(floors_.at(field)) + " " + unit(field),
                                       "Below the fabrication floor for " + field};
            if (n < 0 || (n == 0 && field != "max_skew")) throw std::invalid_argument("invalid limit");
            return n;
        };
        if (query) {
            const auto &rule = *query;
            if (rule.id.size() > 256 || rule.id.find_first_of("\r\n") != rule.id.npos)
                throw std::invalid_argument("Use a rule name of at most 256 bytes on one line.");
            if (rule.id.find_first_not_of(" \t") == rule.id.npos) throw std::invalid_argument("missing rule id");
            if (rule.query.empty()) {
                if (!rule.literal.empty() || !next->rules.erase(rule.id))
                    throw std::invalid_argument("invalid removal");
            } else {
                auto matches = highlight(rule.query);
                if (matches.error) throw *matches.error;
                next->rules[rule.id] = {rule, parse(rule.field, rule.literal, rule.verified_waiver), matches.instances};
            }
        }
        std::vector<WorkbookEdit> native;
        std::map<WorkbookCell, std::optional<double>> patch;
        for (auto &edit : edits) {
            auto cell = canonical_cell(edit.cell);
            const auto &field = cell.field;
            if (!classes_.contains(cell.row) ||
                (!cell.other.empty() && (!classes_.contains(cell.other) || field != "clearance")) ||
                (!cell.layer.empty() && engine.layer_index(cell.layer) < 0) || !cell.region.empty() ||
                std::find(fields.begin(), fields.end(), field) == fields.end())
                throw std::invalid_argument("invalid scope or field");
            std::optional<double> n;
            if (!edit.expression.empty()) n = parse(field, edit.expression, waived);
            if (patch.contains(cell)) {
                if (patch.at(cell) != n) throw std::invalid_argument("conflicting symmetric cells");
                continue;
            }
            patch[cell] = n;
            if (n)
                next->cells[cell] = {*n, waived, edit.expression};
            else
                next->cells.erase(cell);
            if (field == "width" || field == "via_size" || field == "clearance" ||
                field == "diff_pair_gap" || field == "max_skew")
                native.push_back(edit);
            for (int i = 0; i < engine.num_nets(); ++i) {
                auto &classes = engine.net_classes_for(i);
                for (auto &nc : classes)
                    if (nc == cell.row || nc == cell.other) p.affected_nets.insert(engine.net_name(i));
            }
        }
        if (sets || !native.empty()) {
            auto book = std::make_shared<ConstraintWorkbook>(*next->book);
            auto delta = sets ? book->preview_sets(*sets) : book->preview(native);
            p.affected_nets.insert(delta.affected_nets.begin(), delta.affected_nets.end());
            if (!delta.ok()) throw std::invalid_argument(delta.error);
            book->commit(delta);
            next->book = std::move(book);
        }
        for (auto &[cell, v] : next->cells) {
            if (cell.field != "min_width" && cell.field != "max_width" && cell.field != "width") continue;
            auto bound = [&](std::string key, double fallback) {
                auto c = cell;
                c.field = key;
                if (!next->cells.contains(c)) c.layer.clear();
                return next->cells.contains(c) ? next->cells.at(c).value : fallback;
            };
            const auto lo = bound("min_width", 0), hi = bound("max_width", 1e100), width = bound("width", lo);
            if (width < lo || width > hi) throw std::invalid_argument("inconsistent width bounds");
        }
        auto compare = [&](const std::string &field, const Object &a, const Object *b, std::optional<double> measured) {
            if (query) {
                auto applies = [&](const State &state) {
                    const auto it = state.rules.find(query->id);
                    if (it == state.rules.end() || it->second.source.field != field) return false;
                    const auto &matches = it->second.matches;
                    return matches.contains({a.id, a.layer}) || (b && matches.contains({b->id, b->layer}));
                };
                if (!applies(*live_) && !applies(*next)) return;
            }
            auto check_limit = [&](const State &state) {
                auto trace = resolve(state, field, a, b);
                // The min_width and max_width cells check the set bounds separately.
                if (field == "width" && trace.native && trace.winner == "CSet " + a.net + " width" &&
                    state.book->net_sets().contains(a.net)) return std::optional<double>{};
                return trace.value;
            };
            auto before = check_limit(*live_), after = check_limit(*next);
            if (before != after) {
                if (!a.net.empty()) p.affected_nets.insert(a.net);
                if (b) p.affected_nets.insert(b->net);
            }
            if (!measured) return;
            auto fails = [&](const auto &limit) {
                if (!limit) return false;
                if (field == "max_width" || field == "max_skew") return *measured > *limit;
                if (field == "target_zdiff") return *measured != *limit;
                return *measured < *limit;
            };
            const MatrixViolation issue{field, a.id, b ? b->id : "", a.layer};
            if (fails(after)) next->drc.insert(issue);
            else next->drc.erase(issue);
            if (fails(before) != fails(after)) (fails(after) ? p.introduced : p.resolved).insert(issue);
        };
        std::set<std::string> changed;
        if (sets) {
            changed = {"width", "min_width", "max_width", "diff_pair_gap", "diff_pair_width", "target_zdiff", "max_skew"};
            const auto has_spacing = [](const ConstraintWorkbook &book) {
                return std::ranges::any_of(book.set_rules(), [](const DruRule &r) {
                    return r.constraints.front().kind == "clearance";
                });
            };
            if (has_spacing(workbook()) || has_spacing(*next->book)) changed.insert("clearance");
        }
        for (auto &edit : edits)
            changed.insert(edit.cell.field);
        if (query) {
            if (auto it = live_->rules.find(query->id); it != live_->rules.end())
                changed.insert(it->second.source.field);
            if (!query->query.empty()) changed.insert(query->field);
        }
        for (const auto &[id, a] : objects())
            for (auto &field : changed) {
                auto key = field == "min_width" || field == "max_width" ? "width" : field;
                std::optional<double> measured;
                if (a.measured.contains(key)) measured = a.measured.at(key);
                compare(field, a, nullptr, measured);
            }
        if (changed.contains("clearance")) {
            // Bound the sweep by both revisions. A removed rule can resolve a distant pair.
            double reach = std::max(pad_reach_, floors_.at("clearance"));
            for (const auto *state : {live_.get(), static_cast<const State *>(next.get())}) {
                reach = std::max(reach, state->book->engine().pair_clearance_bound_um());
                for (const auto &[name, rule] : state->rules)
                    if (rule.source.field == "clearance") reach = std::max(reach, rule.value);
            }
            struct Item { Box box; const Object *object; };
            std::map<std::string, std::vector<Item>> layers;
            for (const auto &[id, o] : objects()) {
                if (o.net.empty()) continue;
                auto box = o.geometry.bbox();
                if (o.arc)
                    for (const auto &chord : o.arc->chords(true))
                        box.add(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2).bbox());
                layers[o.layer].push_back({box, &o});
            }
            size_t budget = 2000000;
            for (auto &[layer, items] : layers) {
                std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.box.x0 < b.box.x0; });
                for (auto i = items.begin(); i != items.end(); ++i) {
                    const auto box = i->box.inflated(reach);
                    for (auto j = i + 1; j != items.end() && j->box.x0 <= box.x1; ++j) {
                        if (!budget--) throw std::invalid_argument("The clearance sweep exceeds two million pairs.");
                        if (j->box.y0 > box.y1 || j->box.y1 < box.y0 || i->object->net == j->object->net) continue;
                        auto a = i->object, b = j->object;
                        if (a->id > b->id) std::swap(a, b);
                        const auto distance = gap(*a, *b);
                        if (distance < reach) compare("clearance", *a, b, distance);
                    }
                }
            }
        }
        next->markers.clear();
        for (const auto &v : next->drc) {
            next->markers.insert(v.a);
            if (!v.b.empty()) next->markers.insert(v.b);
        }
        p.base_ = live_;
        p.next_ = next;
        p.revision_ = revision_;
    } catch (const MatrixDiagnostic &d) {
        p.error = d;
    } catch (const std::invalid_argument &e) {
        p.error = MatrixDiagnostic{0, 1, 1, "valid edit", e.what()};
    }
    return p;
}
GuiConstraintMatrix::Preview GuiConstraintMatrix::preview(const std::vector<WorkbookEdit> &edits, bool waiver) const {
    return stage(edits, waiver, {});
}
GuiConstraintMatrix::Preview GuiConstraintMatrix::preview_sets(const CSetDocument &sets) const {
    return stage({}, false, {}, &sets);
}

GuiConstraintMatrix::Preview GuiConstraintMatrix::reset_to_template(const CSetTarget &target,
                                                                   std::optional<CSetField> field) const {
    auto doc = workbook().sets().document();
    const auto it = doc.bindings.find(target);
    if (it == doc.bindings.end()) {
        Preview p;
        p.error = MatrixDiagnostic{0, 1, 1, "bound target", "Select a bound target."};
        return p;
    }
    if (field) it->second.local.erase(*field);
    else it->second.local.clear();
    return preview_sets(doc);
}

GuiConstraintMatrix::Preview GuiConstraintMatrix::preview_rule(MatrixRule rule) const { return stage({}, false, rule); }

GuiConstraintMatrix::Preview GuiConstraintMatrix::paste(std::string_view table, char delimiter, std::string layer,
                                                        bool waiver) const {
    try {
        delimiter_check(delimiter);
        if (table.size() > 1048576) throw std::invalid_argument("Paste up to 1 MiB at a time.");
        auto swap = [&](std::string &s) {
            if (delimiter == '\t')
                for (char &c : s)
                    c = c == ',' ? '\t' : c == '\t' ? ',' : c;
        };
        std::string text(table);
        swap(text);
        auto rows = detail::read_csv(text, "matrix", true);
        for (auto &row : rows)
            for (auto &s : row)
                swap(s);
        if (rows.size() < 2 || rows.front().size() < 2) throw std::invalid_argument("empty table");
        auto &header = rows.front();
        const bool pair = header.front() == "clearance";
        if (!pair && header.front() != "class") throw std::invalid_argument("invalid header");
        std::set<std::string> labels(header.begin() + 1, header.end()), seen;
        if (labels.size() + 1 != header.size() || labels.contains(""))
            throw std::invalid_argument("duplicate or empty header");
        for (auto &label : labels)
            if (pair ? !classes_.contains(label) : std::find(fields.begin(), fields.end(), label) == fields.end())
                throw std::invalid_argument("unknown column " + label);
        std::vector<WorkbookEdit> edits;
        for (size_t i = 1; i < rows.size(); ++i) {
            auto &row = rows[i];
            if (row.size() != header.size() || !classes_.contains(row[0]) || !seen.insert(row[0]).second)
                throw std::invalid_argument("duplicate or ragged row");
            for (size_t j = 1; j < row.size(); ++j)
                if (!row[j].empty())
                    edits.push_back({{row[0], pair ? "clearance" : header[j], pair ? header[j] : "", layer},
                                     row[j] == "-" ? "" : row[j]});
        }
        return preview(edits, waiver);
    } catch (const std::invalid_argument &e) {
        Preview p;
        p.error = MatrixDiagnostic{0, 1, 1, "rectangular matrix", e.what()};
        return p;
    }
}
std::string GuiConstraintMatrix::table(bool clearance, char delimiter, std::string layer) const {
    delimiter_check(delimiter);
    std::vector<std::string> columns = clearance ? std::vector<std::string>(classes_.begin(), classes_.end()) : fields;
    std::string out = clearance ? "clearance" : "class";
    for (auto &col : columns)
        out += delimiter + quote_cell(col);
    for (auto &row : classes_) {
        out += "\n" + quote_cell(row);
        for (auto &col : columns) {
            auto c = canonical_cell({row, clearance ? "clearance" : col, clearance ? col : "", layer});
            out += delimiter;
            if (live_->cells.contains(c)) out += quote_cell(live_->cells.at(c).literal);
        }
    }
    return out;
}
bool GuiConstraintMatrix::commit(MatrixView source, const Preview &p) {
    if (!p.ok() || live_ != p.base_ || revision_ != p.revision_) return false;
    undo_.push_back(live_);
    redo_.clear();
    live_ = p.next_;
    editor_ = source;
    ++revision_;
    return true;
}
bool GuiConstraintMatrix::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(live_);
    live_ = undo_.back();
    undo_.pop_back();
    ++revision_;
    return true;
}
bool GuiConstraintMatrix::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(live_);
    live_ = redo_.back();
    redo_.pop_back();
    ++revision_;
    return true;
}
namespace {
constexpr std::string_view begin_matrix = "\n# HyperRoute matrix ";
constexpr std::string_view end_matrix = "# End HyperRoute matrix\n";

std::string record(const std::vector<std::string> &values) {
    std::string out = "[";
    for (const auto &value : values) {
        if (out.size() > 1) out += ',';
        out += quote_kicad_string(value);
    }
    return out + "]";
}

std::string millimetres(double value) {
    const double nm = std::round(value * 1000);
    if (nm / 1000 != value || nm > 2147483647) return {};
    return std::to_string(static_cast<int>(nm) / 1000000) + "." +
           std::to_string(1000000 + static_cast<int>(nm) % 1000000).substr(1) + "mm";
}

std::string set_rule(const DruRule &rule) {
    const auto &c = rule.constraints.front();
    std::string out = "(rule " + quote_kicad_string(rule.name) + " (condition " + quote_kicad_string(rule.condition) +
                      ") (constraint " + c.kind;
    for (const auto &[label, limit] : {std::pair{"min", c.min_um}, {"opt", c.opt_um}, {"max", c.max_um}}) {
        if (!limit) continue;
        const auto mm = millimetres(*limit);
        if (mm.empty()) throw std::invalid_argument("Use whole nanometres in " + rule.name);
        out += " (" + std::string(label) + " " + mm + ")";
    }
    return out + "))\n";
}

std::string native_rule(const std::string &name, const std::string &field, double value,
                        const std::string &condition, const std::string &layer = {}) {
    const std::string kind = field == "width" || field == "min_width" ? "track_width"
                           : field == "via_size" ? "via_diameter"
                           : field == "clearance" || field == "diff_pair_gap" ? field : "";
    const auto mm = millimetres(value);
    if (kind.empty() || condition.empty() || (!layer.empty() && !safe_selector(layer)) ||
        mm.empty())
        return "# HyperRoute only " + quote_kicad_string(name) + "\n";
    return "(rule " + quote_kicad_string(name) + (layer.empty() ? "" : " (layer " + quote_kicad_string(layer) + ")") +
           " (condition " + quote_kicad_string(condition) + ") (constraint " + kind + " (min " + mm + ")))\n";
}
} // namespace

const std::vector<std::string> &GuiConstraintMatrix::columns() { return fields; }
bool GuiConstraintMatrix::flagged(const std::string &id) const { return live_->markers.contains(id); }
const std::set<MatrixViolation> &GuiConstraintMatrix::violations() const { return live_->drc; }

std::string GuiConstraintMatrix::cell(WorkbookCell address) const {
    const auto it = live_->cells.find(canonical_cell(std::move(address)));
    return it == live_->cells.end() ? "" : it->second.literal;
}

std::vector<MatrixRule> GuiConstraintMatrix::rules() const {
    std::vector<MatrixRule> out;
    for (const auto &[id, rule] : live_->rules) out.push_back(rule.source);
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
        return a.priority == b.priority ? a.id > b.id : a.priority < b.priority;
    });
    return out;
}

std::string GuiConstraintMatrix::deck() const {
    std::string out = original_deck_.empty() ? "(version 1)\n" : original_deck_;
    out += begin_matrix;
    out += R"({"schema_version":1,"cells":[)";
    std::string native;
    for (const auto &[c, v] : live_->cells) {
        if (v.waiver) throw std::invalid_argument("Remove the fabrication waiver before export.");
        if (out.back() != '[') out += ',';
        out += record({c.row, c.field, c.other, c.layer, v.literal});
        std::string condition;
        if (safe_selector(c.row) && (c.other.empty() || safe_selector(c.other))) {
            condition = "A.NetClass == '" + c.row + "'";
            if (!c.other.empty()) condition += " && B.NetClass == '" + c.other + "'";
        }
        native += native_rule(ConstraintWorkbook::reference(c), c.field, v.value, condition, c.layer);
    }
    const auto &doc = workbook().sets().document();
    if (!doc.empty()) {
        out += R"(],"sets":)" + quote_kicad_string(doc.to_json()) + R"(,"queries":[)";
        for (const auto &rule : workbook().set_rules()) native += set_rule(rule);
        for (const auto &[net, view] : workbook().net_sets())
            for (const auto &[field, cell] : view) {
                using F = CSetField;
                if (field == F::MinWidthUm || field == F::PreferredWidthUm || field == F::MaxWidthUm ||
                    field == F::DiffGapUm || (field >= F::LineUm && field != F::ShapeUm)) continue;
                native += "# HyperRoute only " + quote_kicad_string(net + " " + cset_field_name(field)) + "\n";
            }
    } else out += R"(],"queries":[)";
    for (const auto &r : rules()) {
        if (r.verified_waiver) throw std::invalid_argument("Remove the fabrication waiver before export.");
        if (out.back() != '[') out += ',';
        out += record({r.id, r.query, r.field, r.literal, std::to_string(r.priority)});
        Parser parser{r.query, rooms_, workbook().engine()};
        parser.parse();
        native += native_rule(r.id, r.field, live_->rules.at(r.id).value, parser.portable ? parser.condition : "");
    }
    out += "]}\n" + native;
    out += end_matrix;
    return out;
}

GuiConstraintMatrix GuiConstraintMatrix::load(const GuiSnapshot &snapshot) {
    const auto &design = *snapshot.design;
    auto board = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    auto project = design.project ? parse_kicad_project_rules(*design.project) : KiCadDesignRules{};
    std::vector<BoardRoom> rooms;
    for (const auto &z : board.zones)
        if (z.is_keepout && !z.name.empty() && z.cutouts_um.empty()) rooms.push_back({z.name, z.name, z.outline_um});
    DruEngineConfig config;
    config.raw_dru_text = design.rules.value_or("");
    const auto start = config.raw_dru_text.find(begin_matrix);
    if (start == std::string::npos) return GuiConstraintMatrix(std::move(board), project, config, rooms);
    const auto end = config.raw_dru_text.find(end_matrix, start);
    if (end == std::string::npos || config.raw_dru_text.find(begin_matrix, start + 1) != std::string::npos)
        throw std::invalid_argument("Check the matrix block in the rule file.");
    const auto block = config.raw_dru_text.substr(start, end + end_matrix.size() - start);
    config.raw_dru_text.erase(start, block.size());
    GuiConstraintMatrix matrix(std::move(board), project, config, rooms);
    const auto json = block.substr(begin_matrix.size(), block.find('\n', 1) - begin_matrix.size());
    using namespace rule_json;
    const auto root = parse(json, {"schema_version", "cells", "queries", "sets"});
    std::vector<WorkbookEdit> edits;
    for (const auto &row : get(root, "cells", Kind::Array).arr_val) {
        const auto &v = row.arr_val;
        if (v.size() != 5) throw std::invalid_argument("Check the matrix cell.");
        edits.push_back({{text(v[0]), text(v[1]), v[2].str_val, v[3].str_val}, text(v[4])});
    }
    auto restore = [&](const Preview &p) {
        if (!p.ok()) throw std::invalid_argument(p.error->message + " " + p.error->expected);
        matrix.live_ = p.next_;
    };
    if (!edits.empty()) restore(matrix.preview(edits));
    if (root.obj_val.contains("sets")) restore(matrix.preview_sets(CSetDocument::from_json(text(root, "sets"))));
    for (const auto &row : get(root, "queries", Kind::Array).arr_val) {
        const auto &v = row.arr_val;
        if (v.size() != 5) throw std::invalid_argument("Check the matrix query.");
        restore(matrix.preview_rule({text(v[0]), text(v[1]), text(v[2]), text(v[3]), std::stoi(text(v[4]))}));
    }
    if (!matrix.deck().ends_with(block)) throw std::invalid_argument("The matrix and the generated rules differ.");
    return matrix;
}

std::string GuiConstraintMatrix::canonical(MatrixView) const {
    std::string out = workbook().to_json();
    auto add = [&](const std::string &s) { out += std::to_string(s.size()) + ":" + s; };
    for (auto &[c, v] : live_->cells) {
        out += "C";
        add(ConstraintWorkbook::reference(c));
        add(v.literal);
        add(std::to_string(v.waiver));
    }
    for (auto &[id, r] : live_->rules) {
        out += "R";
        add(id);
        add(r.source.field);
        add(r.source.query);
        add(r.source.literal);
        add(std::to_string(r.source.priority));
        add(std::to_string(r.source.verified_waiver));
    }
    return out;
}
} // namespace kr
