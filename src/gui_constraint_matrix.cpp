// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_constraint_matrix.hpp"
#include "assembly_csv.hpp"
#include <charconv>
#include <functional>
#include <stdexcept>

namespace kr {
namespace {
using Object = MatrixObject;
using Predicate = std::function<bool(const Object &)>;
const std::vector<std::string> fields = {"width",        "min_width",       "max_width",     "via_drill",
                                         "annular_ring", "diff_pair_width", "diff_pair_gap", "max_skew",
                                         "target_zdiff", "clearance"};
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
struct Parser {
    std::string_view input;
    const std::vector<BoardRoom> &rooms;
    const DruRuleEngine &engine;
    size_t pos = 0;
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
        auto suffix = word();
        auto expected = unit(field);
        if (expected == "um" && suffix == "mm")
            value *= 1000;
        else if (expected == "um" && suffix == "mil")
            value *= 25.4;
        else if (suffix != lower(expected))
            error(at, expected, "incompatible unit");
        if (!std::isfinite(value)) error(start, "finite quantity");
        return value;
    }
    void finish() {
        spaces();
        if (pos != input.size()) error(pos, "end of expression");
    }
    Predicate expression(int depth = 0) {
        auto p = conjunction(depth);
        while (keyword("or")) {
            auto q = conjunction(depth);
            p = [a = std::move(p), b = std::move(q)](auto &o) { return a(o) || b(o); };
        }
        return p;
    }
    Predicate conjunction(int depth) {
        auto p = term(depth);
        while (keyword("and")) {
            auto q = term(depth);
            p = [a = std::move(p), b = std::move(q)](auto &o) { return a(o) && b(o); };
        }
        return p;
    }
    Predicate term(int depth) {
        spaces();
        if (depth > 64) error(pos, "shallower query");
        if (keyword("not")) return [p = term(depth + 1)](auto &o) { return !p(o); };
        if (take("(")) {
            auto p = expression(depth + 1);
            expect(")");
            return p;
        }
        const auto at = pos;
        auto key = word();
        if (key == "ispad" || key == "isvia" || key == "isfootprint") {
            if (take("(")) expect(")");
            return [kind = key.substr(2)](auto &o) { return lower(o.kind) == kind; };
        }
        std::string op, value;
        if (key == "innetclass" || key == "inroom" || key == "onlayer" || key == "netmatches" ||
            key == "componentclass") {
            expect("(");
            value = quoted();
            expect(")");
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
    ConstraintWorkbook book;
    std::map<WorkbookCell, Setting> cells;
    std::map<std::string, Rule> rules;
};

GuiConstraintMatrix::GuiConstraintMatrix(KiCadPcb board, KiCadDesignRules rules, DruEngineConfig config,
                                         std::vector<BoardRoom> rooms, std::vector<Object> extra,
                                         std::map<std::string, double> floors)
    : rooms_(std::move(rooms)), floors_(std::move(floors)) {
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
    live_ = std::make_shared<State>(State{ConstraintWorkbook(board, rules, config), {}, {}});
    auto &engine = workbook().engine();
    const auto native = rules.board_rules;
    auto fab = engine.active_fab_floor();
    auto protect = [&](std::string key, double floor) { floors_[key] = std::max(floors_[key], floor); };
    protect("clearance", std::max(fab.min_clearance_um, native.min_clearance_um.value_or(0)));
    protect("width", std::max(fab.min_track_width_um, native.min_track_width_um.value_or(0)));
    if (floors_.contains("min_width")) protect("width", floors_.at("min_width"));
    protect("via_drill", std::max(fab.min_via_drill_um, native.min_via_drill_um.value_or(0)));
    protect("annular_ring", native.min_via_annular_width_um.value_or(0));
    for (auto key : {"min_width", "max_width", "diff_pair_width"})
        protect(key, floors_.at("width"));
    protect("diff_pair_gap", floors_.at("clearance"));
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
            objects_.emplace(std::pair{o.id, l}, o);
        }
    };
    for (auto &o : extra)
        add(o);
    for (auto &fp : board.footprints) {
        Object f{fp.uuid, "", fp.layer, "footprint", fp.reference};
        f.geometry = Shape::circle(fp.position_um, 0);
        add(f);
        for (auto &p : fp.pads) {
            Object o{p.uuid, p.net_name,   p.copper_layers.empty() ? fp.layer : p.copper_layers.front(),
                     "pad",  fp.reference, p.pad_number};
            o.geometry = p.copper_shape_world();
            add(o, p.copper_layers);
        }
    }
    auto track = [](const KiCadSegment &t) {
        Object o{t.uuid, t.net_name, t.layer, "track"};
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
        Object o{v.uuid, v.net_name, v.start_layer, "via"};
        o.geometry = Shape::circle(v.position_um, v.size_um / 2);
        o.measured = {{"via_drill", v.drill_um}, {"annular_ring", (v.size_um - v.drill_um) / 2}};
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
            Object o{z.uuid, z.net_name, z.layers.front(), "zone"};
            o.geometry = z.area();
            add(o, z.layers);
        }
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
const ConstraintWorkbook &GuiConstraintMatrix::workbook() const { return live_->book; }

MatrixMatches GuiConstraintMatrix::highlight(std::string_view expression) const {
    MatrixMatches result;
    try {
        auto matches = Parser{expression, rooms_, workbook().engine()}.parse();
        for (auto &[id, o] : objects_)
            if (matches(o)) {
                result.ids.insert(o.id);
                result.instances.insert(id);
            }
    } catch (const MatrixDiagnostic &d) {
        result.error = d;
    }
    return result;
}

MatrixTrace GuiConstraintMatrix::resolve(const State &state, const std::string &field, const Object &a,
                                         const Object *b) const {
    MatrixTrace trace;
    const auto &engine = state.book.engine();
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
        if (trace.native) {
            trace.value = trace.native->effective.effective_um;
            trace.winner = trace.native->effective.source_name;
        } else if (field == "diff_pair_gap" || field == "max_skew") {
            auto limit = state.book.limit(a.net, a.layer, field);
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
        if (!b.empty() && !objects_.contains({b, layer})) {
            for (auto it = objects_.lower_bound({a, {}}); it != objects_.end() && it->first.first == a; ++it)
                if (objects_.contains({b, it->second.layer})) {
                    layer = it->second.layer;
                    break;
                }
        }
    }
    return resolve(*live_, field, objects_.at({a, layer}), b.empty() ? nullptr : &objects_.at({b, layer}));
}

GuiConstraintMatrix::Preview GuiConstraintMatrix::stage(const std::vector<WorkbookEdit> &edits, bool waived,
                                                        std::optional<MatrixRule> query) const {
    Preview p;
    try {
        auto next = std::make_shared<State>(*live_);
        auto &engine = workbook().engine();
        auto parse = [&](const std::string &field, const std::string &expr, bool waiver) {
            if (std::find(fields.begin(), fields.end(), field) == fields.end())
                throw std::invalid_argument("unknown field " + field);
            Parser parser{expr, rooms_, engine};
            const double n = parser.number(field);
            parser.finish();
            if (n < 0 || (n == 0 && field != "max_skew")) throw std::invalid_argument("invalid limit");
            if (floors_.contains(field) && n < floors_.at(field) && !waiver)
                throw MatrixDiagnostic{0, 1, 1, field + " >= " + std::to_string(floors_.at(field)) + " " + unit(field),
                                       "below fabrication floor"};
            return n;
        };
        if (query) {
            const auto &rule = *query;
            if (rule.id.empty()) throw std::invalid_argument("missing rule id");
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
            if (field == "width" || field == "clearance" || field == "diff_pair_gap" || field == "max_skew")
                native.push_back(edit);
            for (int i = 0; i < engine.num_nets(); ++i) {
                auto &classes = engine.net_classes_for(i);
                for (auto &nc : classes)
                    if (nc == cell.row || nc == cell.other) p.affected_nets.insert(engine.net_name(i));
            }
        }
        if (!native.empty()) {
            auto delta = next->book.preview(native);
            if (!delta.ok()) throw std::invalid_argument(delta.error);
            next->book.commit(delta);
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
            auto before = resolve(*live_, field, a, b).value, after = resolve(*next, field, a, b).value;
            if (before == after) return;
            if (!a.net.empty()) p.affected_nets.insert(a.net);
            if (b) p.affected_nets.insert(b->net);
            if (b) measured = gap(a, *b);
            if (!measured) return;
            auto fails = [&](const auto &limit) {
                if (!limit) return false;
                if (field == "max_width" || field == "max_skew") return *measured > *limit;
                if (field == "target_zdiff") return *measured != *limit;
                return *measured < *limit;
            };
            if (fails(before) != fails(after))
                (fails(after) ? p.introduced : p.resolved).insert({field, a.id, b ? b->id : "", a.layer});
        };
        std::set<std::string> changed;
        for (auto &edit : edits)
            changed.insert(edit.cell.field);
        if (query) {
            if (auto it = live_->rules.find(query->id); it != live_->rules.end())
                changed.insert(it->second.source.field);
            if (!query->query.empty()) changed.insert(query->field);
        }
        for (auto &[id, a] : objects_)
            for (auto &field : changed) {
                auto key = field == "min_width" || field == "max_width" ? "width" : field;
                std::optional<double> measured;
                if (a.measured.contains(key)) measured = a.measured.at(key);
                compare(field, a, nullptr, measured);
                if (field == "clearance" && !a.net.empty())
                    for (auto it = objects_.upper_bound(id); it != objects_.end(); ++it) {
                        auto &b = it->second;
                        if (a.layer == b.layer && a.net != b.net && !b.net.empty()) compare(field, a, &b, {});
                    }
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
GuiConstraintMatrix::Preview GuiConstraintMatrix::preview_rule(MatrixRule rule) const { return stage({}, false, rule); }

GuiConstraintMatrix::Preview GuiConstraintMatrix::paste(std::string_view table, char delimiter, std::string layer,
                                                        bool waiver) const {
    try {
        delimiter_check(delimiter);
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
