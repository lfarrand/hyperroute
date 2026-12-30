// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiphysics_spec_oplog.hpp"
#include "kr/portable_from_chars.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::study {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using namespace std::string_view_literals;

void require(bool ok, const char* error) {
    if (!ok) throw std::invalid_argument(error);
}

constexpr std::array units{"1"sv, "m"sv, "K"sv, "A"sv, "W"sv, "Pa"sv, "Hz"sv, "s"sv, "V"sv, "J"sv};
constexpr std::array stages{"geometry"sv, "mesh"sv, "solution"sv, "plots"sv};
// Exponents of kg, m, s, A, K, indexed by Unit.
using Dimension = std::array<int, 5>;
constexpr Dimension dimensions[] = {
    {},          {0, 1},     {0, 0, 0, 0, 1}, {0, 0, 0, 1},   {1, 2, -3},
    {1, -1, -2}, {0, 0, -1}, {0, 0, 1},       {1, 2, -3, -1}, {1, 2, -2}};
struct Quantity {
    double value;
    Dimension dim;
};

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool identifier(char c) {
    return letter(c) || (c >= '0' && c <= '9');
}
bool present(std::string_view s) {
    return std::ranges::any_of(s, [](unsigned char c) { return c > 32 && c != 127; });
}

// The shared parser validates escaped Unicode. Also reject malformed raw
// UTF-8 before it can appear in a canonical document or audit record.
void validate_utf8(std::string_view s) {
    unsigned pending = 0, low = 0x80, high = 0xbf;
    for (unsigned char c : s) {
        if (pending) {
            require(c >= low && c <= high, "spec.utf8");
            --pending;
            low = 0x80;
            high = 0xbf;
        } else if (c >= 0x80) {
            require(c >= 0xc2 && c <= 0xf4, "spec.utf8");
            pending = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            if (c == 0xe0) low = 0xa0;
            if (c == 0xed) high = 0x9f;
            if (c == 0xf0) low = 0x90;
            if (c == 0xf4) high = 0x8f;
        }
    }
    require(!pending, "spec.utf8");
}

class Evaluator {
public:
    explicit Evaluator(const Spec& spec) : spec_(spec) {}

    Quantity resolve(const std::string& name, unsigned depth = 0) {
        if (auto it = memo_.find(name); it != memo_.end()) return it->second;
        require(spec_.parameters.contains(name) && active_.insert(name).second, "spec.reference");
        const auto& p = spec_.parameters.at(name);
        require(!name.empty() && letter(name.front()) && std::ranges::all_of(name, identifier) &&
                    static_cast<unsigned>(p.unit) < units.size() &&
                    static_cast<unsigned>(p.affects) < stages.size(),
                "spec.parameter");
        Quantity q{p.value, dimensions[static_cast<unsigned>(p.unit)]};
        require(std::isfinite(p.min) && std::isfinite(p.max) && p.min <= p.value && p.value <= p.max,
                "spec.bounds");
        std::string_view expr = p.expression;
        if (!expr.empty()) {
            require(expr.size() <= 4096, "spec.expression_length");
            auto result = sum(expr, depth + 1);
            require(peek(expr) == 0 && expr.empty() && q.dim == result.dim, "spec.expression");
            require(p.min <= result.value && result.value <= p.max, "spec.derived_bounds");
            q = result;
        }
        active_.erase(name);
        memo_.emplace(name, q);
        return q;
    }

private:
    static char peek(std::string_view& s) {
        while (!s.empty() && detail::is_ascii_space(s.front()))
            s.remove_prefix(1);
        return s.empty() ? 0 : s.front();
    }
    Quantity atom(std::string_view& s, unsigned depth) {
        require(depth <= 64, "spec.depth");
        const char c = peek(s);
        require(!s.empty(), "spec.operand");
        if (c == '(') {
            s.remove_prefix(1);
            auto q = sum(s, depth + 1);
            require(peek(s) == ')', "spec.parenthesis");
            s.remove_prefix(1);
            return q;
        }
        if (c == '-' || c == '+') {
            s.remove_prefix(1);
            auto q = atom(s, depth + 1);
            if (c == '-') q.value = -q.value;
            return q;
        }
        if (letter(c)) {
            auto end = std::ranges::find_if_not(s, identifier);
            std::string name(s.begin(), end);
            s.remove_prefix(name.size());
            return resolve(name, depth);
        }
        double value = 0;
        auto r = kr::from_chars_double(s.data(), s.data() + s.size(), value);
        require(r.ec == std::errc{} && std::isfinite(value), "spec.number");
        s.remove_prefix(r.ptr - s.data());
        return {value, {}};
    }
    Quantity product(std::string_view& s, unsigned depth) {
        auto q = atom(s, depth);
        while (peek(s) == '*' || peek(s) == '/') {
            const bool divide = s.front() == '/';
            s.remove_prefix(1);
            auto rhs = atom(s, depth);
            require(!divide || rhs.value != 0, "spec.division");
            q.value = divide ? q.value / rhs.value : q.value * rhs.value;
            require(std::isfinite(q.value), "spec.overflow");
            for (std::size_t i = 0; i < q.dim.size(); ++i)
                q.dim[i] += divide ? -rhs.dim[i] : rhs.dim[i];
        }
        return q;
    }
    Quantity sum(std::string_view& s, unsigned depth) {
        auto q = product(s, depth);
        while (peek(s) == '+' || peek(s) == '-') {
            const bool minus = s.front() == '-';
            s.remove_prefix(1);
            auto rhs = product(s, depth);
            require(q.dim == rhs.dim, "spec.dimension");
            q.value += minus ? -rhs.value : rhs.value;
            require(std::isfinite(q.value), "spec.overflow");
        }
        return q;
    }
    const Spec& spec_;
    std::set<std::string> active_;
    std::map<std::string, Quantity> memo_;
};

Json parse_json(std::string_view text) {
    Json result;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(result, error)) throw std::invalid_argument(error);
    return result;
}
Json make(Kind kind) {
    Json j;
    j.kind = kind;
    return j;
}
Json str(std::string_view s) {
    auto j = make(Kind::String);
    j.str_val = s;
    return j;
}
Json number(double x) {
    auto j = make(Kind::Number);
    j.num_val = x;
    return j;
}
std::string quote(std::string_view text) {
    validate_utf8(text);
    constexpr std::string_view hex = "0123456789abcdef";
    std::string result = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            result += "\\u00";
            result += hex[c / 16];
            result += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') result += '\\';
            result += static_cast<char>(c);
        }
    }
    return result + '"';
}
std::string encode(const Json& j) {
    if (j.kind == Kind::String) return quote(j.str_val);
    if (j.kind == Kind::Number) {
        char buf[64];
        auto r = std::to_chars(buf, buf + sizeof(buf), j.num_val == 0 ? 0.0 : j.num_val,
                               std::chars_format::general);
        return {buf, r.ptr};
    }
    if (j.kind == Kind::Bool) return j.bool_val ? "true" : "false";
    if (j.kind == Kind::Null) return "null";
    std::string result = j.kind == Kind::Object ? "{" : "[";
    for (auto& [key, v] : j.obj_val) {
        if (result.size() > 1) result += ',';
        result += quote(key);
        result += ':';
        result += encode(v);
    }
    for (auto& v : j.arr_val) {
        if (result.size() > 1) result += ',';
        result += encode(v);
    }
    return result + (j.kind == Kind::Object ? '}' : ']');
}
const Json& get(const Json& j, const std::string& key, Kind kind) {
    auto it = j.obj_val.find(key);
    require(it != j.obj_val.end() && it->second.kind == kind, "spec.member");
    return it->second;
}
const std::string& text(const Json& j, const std::string& key) {
    return get(j, key, Kind::String).str_val;
}

constexpr std::pair<const char*, Bindings Spec::*> blocks[] = {{"board", &Spec::board},
                                                               {"geometry", &Spec::geometry},
                                                               {"materials", &Spec::materials},
                                                               {"physics", &Spec::physics},
                                                               {"bc", &Spec::bc},
                                                               {"coupling", &Spec::coupling},
                                                               {"mesh", &Spec::mesh},
                                                               {"study", &Spec::study},
                                                               {"datasets", &Spec::datasets},
                                                               {"plots", &Spec::plots}};
constexpr std::pair<const char*, std::vector<std::string> Spec::*> lists[] = {
    {"assumptions", &Spec::assumptions}, {"missing", &Spec::missing}};

Json document(const Spec& spec) {
    spec.values();
    auto doc = make(Kind::Object);
    auto& root = doc.obj_val;
    root["schema"] = str(Spec::schema);
    auto& parameters = root["parameters"] = make(Kind::Object);
    for (auto& [name, p] : spec.parameters) {
        auto& item = parameters.obj_val[name] = make(Kind::Object);
        item.obj_val = {{"value", number(p.value)},
                        {"min", number(p.min)},
                        {"max", number(p.max)},
                        {"unit", str(units[static_cast<unsigned>(p.unit)])},
                        {"affects", str(stages[static_cast<unsigned>(p.affects)])},
                        {"expression", str(p.expression)}};
    }
    for (auto [name, member] : blocks) {
        auto& obj = root[name] = make(Kind::Object);
        for (auto& [key, v] : spec.*member) {
            require(present(key) && present(v), "spec.binding");
            obj.obj_val[key] = str(v);
        }
    }
    for (auto [name, member] : lists) {
        auto& list = root[name] = make(Kind::Array);
        for (auto& item : spec.*member) {
            require(present(item), "spec.note");
            list.arr_val.push_back(str(item));
        }
    }
    return doc;
}
Spec decode(const Json& doc) {
    require(text(doc, "schema") == Spec::schema &&
                doc.obj_val.size() == 2 + std::size(blocks) + std::size(lists),
            "spec.schema");
    Spec spec;
    for (auto& [name, item] : get(doc, "parameters", Kind::Object).obj_val) {
        require(item.obj_val.size() == 6, "spec.parameter_keys");
        auto unit = std::ranges::find(units, text(item, "unit")) - units.begin();
        auto stage = std::ranges::find(stages, text(item, "affects")) - stages.begin();
        spec.parameters[name] = {get(item, "value", Kind::Number).num_val,
                                 get(item, "min", Kind::Number).num_val,
                                 get(item, "max", Kind::Number).num_val,
                                 static_cast<Unit>(unit),
                                 static_cast<Stage>(stage),
                                 text(item, "expression")};
    }
    for (auto [name, member] : blocks)
        for (auto& [key, value] : get(doc, name, Kind::Object).obj_val) {
            require(value.kind == Kind::String, "spec.binding_type");
            (spec.*member)[key] = value.str_val;
        }
    for (auto [name, member] : lists)
        for (auto& item : get(doc, name, Kind::Array).arr_val) {
            require(item.kind == Kind::String, "spec.note_type");
            (spec.*member).push_back(item.str_val);
        }
    return spec;
}

std::string token(std::string_view raw) {
    std::string result;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '~')
            result += raw[i];
        else {
            ++i;
            require(i < raw.size() && (raw[i] == '0' || raw[i] == '1'), "spec.escape");
            result += raw[i] == '0' ? '~' : '/';
        }
    }
    return result;
}
std::size_t index(const std::string& key, std::size_t size, bool insert) {
    if (insert && key == "-") return size;
    std::size_t i = 0;
    auto end = key.data() + key.size();
    auto r = std::from_chars(key.data(), end, i);
    require(r.ec == std::errc{} && r.ptr == end && (key.size() == 1 || key[0] != '0') &&
                (i < size || (insert && i == size)),
            "spec.index");
    return i;
}

// Apply one operation and capture the previous value before overwriting it.
// Array insertion always creates a slot, even at an existing index.
Json mutate(Json& doc, const Json& op) {
    auto path = text(op, "path");
    require(std::ranges::count(path, '/') <= 32, "spec.path_depth");
    const auto kind = text(op, "op");
    const bool add = kind == "add", remove = kind == "remove";
    require(add || remove || kind == "replace", "spec.op");
    require(remove || op.obj_val.contains("value"), "spec.value");
    Json value = remove ? Json{} : op.obj_val.at("value");
    Json* parent = &doc;
    Json previous;
    bool created = false;
    if (path.empty()) {
        previous = std::exchange(doc, std::move(value));
    } else {
        require(path.front() == '/', "spec.path");
        std::size_t start = 1;
        for (;;) {
            auto slash = path.find('/', start);
            auto key = token(std::string_view(path).substr(start, slash - start));
            const bool last = slash == path.npos;
            if (parent->kind == Kind::Array) {
                auto& a = parent->arr_val;
                auto i = index(key, a.size(), last && add);
                if (!last)
                    parent = &a[i];
                else if (add) {
                    path.replace(start, path.npos, std::to_string(i));
                    a.insert(a.begin() + i, std::move(value));
                    created = true;
                } else {
                    previous = std::exchange(a[i], std::move(value));
                    if (remove) a.erase(a.begin() + i);
                }
            } else {
                require(parent->kind == Kind::Object, "spec.parent");
                auto& obj = parent->obj_val;
                created = !obj.contains(key);
                require(!created || (last && add), "spec.target");
                if (!last)
                    parent = &obj.at(key);
                else {
                    previous = std::exchange(obj[key], std::move(value));
                    if (remove) obj.erase(key);
                }
            }
            if (last) break;
            start = slash + 1;
        }
    }
    Json inverse = make(Kind::Object);
    inverse.obj_val["op"] = str(created ? "remove" : remove ? "add" : "replace");
    inverse.obj_val["path"] = str(path);
    if (!created) inverse.obj_val["value"] = std::move(previous);
    return inverse;
}

Invalidation changed(const Spec& a, const Spec& b) {
    Invalidation dirty;
    auto mark = [&](Stage stage) {
        dirty.geometry |= stage <= Stage::geometry;
        dirty.mesh |= stage <= Stage::mesh;
        dirty.solution |= stage <= Stage::solution;
        dirty.plots = true;
    };
    if (a.board != b.board || a.geometry != b.geometry) mark(Stage::geometry);
    if (a.mesh != b.mesh) mark(Stage::mesh);
    if (a.bc != b.bc || a.materials != b.materials || a.physics != b.physics ||
        a.coupling != b.coupling || a.study != b.study)
        mark(Stage::solution);
    if (a.datasets != b.datasets || a.plots != b.plots) mark(Stage::plots);
    auto av = a.values(), bv = b.values();
    for (auto& [name, p] : a.parameters)
        if (!b.parameters.contains(name) || b.parameters.at(name) != p || av.at(name) != bv.at(name))
            mark(p.affects);
    for (auto& [name, p] : b.parameters)
        if (!a.parameters.contains(name) || a.parameters.at(name) != p) mark(p.affects);
    return dirty;
}

std::string digest(const Entry& e) {
    // Length framing keeps arbitrary actor/reason bytes unambiguous.
    std::string bytes;
    for (auto* s : {&e.previous_sha256, &e.before_sha256, &e.after_sha256, &e.actor, &e.reason, &e.patch,
                    &e.inverse})
        bytes += std::to_string(s->size()) + ":" + *s;
    const auto& d = e.invalidated;
    for (bool bit : {e.valid, e.undo, d.geometry, d.mesh, d.solution, d.plots})
        bytes += bit ? '1' : '0';
    return input_sha256(bytes);
}
} // namespace

std::map<std::string, double> Spec::values() const {
    Evaluator eval(*this);
    std::map<std::string, double> result;
    for (auto& [name, p] : parameters)
        result[name] = eval.resolve(name).value;
    return result;
}
std::string Spec::canonical() const {
    return encode(document(*this));
}
std::string Spec::sha256() const {
    return input_sha256(canonical());
}
Spec Spec::parse(std::string_view json) {
    auto spec = decode(parse_json(json));
    document(spec);
    return spec;
}

OpLog::OpLog(Spec initial) : spec_(std::move(initial)) {
    document(spec_);
}

Entry OpLog::apply(std::string_view patch, std::string actor, std::string reason, bool undo) {
    constexpr auto prefix = "local_ai:"sv;
    require(actor == "user" || (actor.starts_with(prefix) && actor.size() > prefix.size() &&
                                actor.find_first_not_of(
                                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-",
                                    prefix.size()) == actor.npos &&
                                present(reason)),
            "spec.actor");
    validate_utf8(reason);
    Json changes = parse_json(patch);
    require(!changes.arr_val.empty(), "spec.patch");
    auto doc = document(spec_);
    Entry e;
    e.actor = std::move(actor);
    e.reason = std::move(reason);
    e.before_sha256 = input_sha256(encode(doc));
    e.previous_sha256 = entries_.empty() ? e.before_sha256 : entries_.back().sha256;
    e.patch = encode(changes);
    auto inverse = make(Kind::Array);
    for (auto& op : changes.arr_val)
        inverse.arr_val.push_back(mutate(doc, op));
    std::ranges::reverse(inverse.arr_val);
    e.inverse = encode(inverse);
    auto next = decode(doc);
    e.after_sha256 = next.sha256();
    e.invalidated = changed(spec_, next);
    e.valid = true;
    e.undo = undo;
    e.sha256 = digest(e);
    if (!undo && pending_.size() == pending_.capacity()) pending_.reserve(2 * pending_.size() + 1);
    entries_.push_back(e);
    if (undo)
        pending_.pop_back();
    else
        pending_.push_back(entries_.size() - 1);
    spec_ = std::move(next);
    return e;
}
Entry OpLog::append(std::string_view patch, std::string actor, std::string reason) {
    return apply(patch, std::move(actor), std::move(reason), false);
}
Entry OpLog::undo() {
    require(!pending_.empty(), "spec.no_undo");
    return apply(entries_[pending_.back()].inverse, "user", "Undo", true);
}
OpLog OpLog::replay(Spec initial, const std::vector<Entry>& history) {
    OpLog result(std::move(initial));
    for (auto& e : history) {
        auto rebuilt = e.undo ? result.undo() : result.append(e.patch, e.actor, e.reason);
        require(rebuilt == e, "spec.chain");
    }
    return result;
}
} // namespace kr::study
