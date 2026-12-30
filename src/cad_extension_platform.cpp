// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cad_extension_platform.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <future>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <type_traits>

namespace kr::cad {
namespace {
using enum Capability;

void ensure(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

struct Guard {
    bool& busy;
    explicit Guard(bool& flag) : busy(flag) {
        ensure(!busy, "Reentrant extension action");
        busy = true;
    }
    ~Guard() { busy = false; }
};

bool valid(const std::string& s) {
    return !s.empty() && s.size() <= 4096 && s.find_first_of("\r\n\0", 0, 3) == s.npos;
}

// One field order for hashing, command emission and parsing. Strings are quoted
// and all dimensions are decimal integer nm in the classic locale.
struct Writer {
    std::ostringstream out;
    Writer() { out.imbue(std::locale::classic()); }
    void field(Nm n) { out << ' ' << n; }
    void field(const std::string& s) {
        ensure(valid(s), "Invalid DOM string");
        out << ' ' << std::quoted(s);
    }
    void field(Point p) {
        field(p.x);
        field(p.y);
    }
    void field(const std::vector<Point>& points) {
        ensure(points.size() >= 3 && points.size() <= 65536, "Invalid zone");
        field(static_cast<Nm>(points.size()));
        for (auto p : points)
            field(p);
    }
};

struct Reader {
    std::istringstream in;
    explicit Reader(const std::string& line) : in(line) { in.imbue(std::locale::classic()); }
    void field(Nm& n) { ensure(bool(in >> n), "Missing coordinate"); }
    void field(std::string& s) { ensure(bool(in >> std::quoted(s)) && valid(s), "Invalid string"); }
    void field(Point& p) {
        field(p.x);
        field(p.y);
    }
    void field(std::vector<Point>& points) {
        Nm count{};
        field(count);
        ensure(count >= 3 && count <= 65536, "Invalid zone length");
        points.resize(static_cast<std::size_t>(count));
        for (auto& p : points)
            field(p);
    }
};

template <class IO, class T> void fields(IO& io, T& object) {
    // Structured bindings keep the codec exhaustive when a DOM type changes.
    using U = std::remove_const_t<T>;
    if constexpr (std::is_same_v<U, Net>) {
        io.field(object.name);
    } else if constexpr (std::is_same_v<U, Footprint> || std::is_same_v<U, Rule>) {
        auto& [a, b] = object;
        io.field(a);
        io.field(b);
    } else if constexpr (std::is_same_v<U, Zone> || std::is_same_v<U, Symbol>) {
        auto& [a, b, c] = object;
        io.field(a);
        io.field(b);
        io.field(c);
    } else if constexpr (std::is_same_v<U, Via>) {
        auto& [a, b, c, d] = object;
        io.field(a);
        io.field(b);
        io.field(c);
        io.field(d);
    } else if constexpr (std::is_same_v<U, Arc>) {
        auto& [a, b, c, d, e, f] = object;
        io.field(a);
        io.field(b);
        io.field(c);
        io.field(d);
        io.field(e);
        io.field(f);
    } else {
        auto& [a, b, c, d, e] = object;
        io.field(a);
        io.field(b);
        io.field(c);
        io.field(d);
        io.field(e);
    }
}

void tables(auto& board, auto visit) {
    visit("footprint", board.footprints);
    visit("pad", board.pads);
    visit("track", board.tracks);
    visit("arc", board.arcs);
    visit("via", board.vias);
    visit("zone", board.zones);
    visit("net", board.nets);
    visit("rule", board.rules);
}

void sheet_tables(auto& sheet, auto visit) {
    visit("symbol", sheet.symbols);
    visit("sheet-net", sheet.nets);
    visit("sheet-rule", sheet.rules);
}

using Rows = std::map<std::string, std::string>;
Rows rows(const Board& board, const Schematic* sheet = nullptr) {
    Rows result;
    auto emit = [&](const char* type, const auto& objects) {
        for (const auto& [key, object] : objects) {
            Writer name, data;
            name.field(key);
            fields(data, object);
            result.emplace(type + name.out.str(), data.out.str());
        }
    };
    tables(board, emit);
    if (sheet) sheet_tables(*sheet, emit);
    return result;
}

std::string difference(const Design& before, const Design& after) {
    auto a = rows(before.board, &before.schematic);
    auto b = rows(after.board, &after.schematic);
    std::string result = "begin\n";
    for (const auto& [key, value] : a)
        if (!b.contains(key)) result += "erase " + key + "\n";
    for (const auto& [key, value] : b)
        if (!a.contains(key) || a.at(key) != value) result += "put " + key + value + "\n";
    return result + "end\n";
}

void execute(Transaction& tx, const std::string& line) {
    Reader reader(line);
    std::string op, type, key;
    reader.in >> op >> type;
    ensure(op == "put" || op == "erase", "Unknown script action");
    reader.field(key);
    bool found = false;
    auto apply = [&](const char* name, auto& objects) {
        if (type != name) return;
        found = true;
        if (op == "erase") {
            ensure(objects.erase(key) == 1, "Missing object");
        } else {
            fields(reader, objects[key]);
        }
    };
    if (type == "symbol" || type.starts_with("sheet-"))
        sheet_tables(tx.schematic(), apply);
    else
        tables(tx.board(), apply);
    ensure(found && reader.in.peek() == std::char_traits<char>::eof(), "Invalid object command");
}

bool length_unit(std::string_view u) {
    return u == "nm" || u == "um" || u == "mm";
}

Nm length(std::string_view s, const Field& f) {
    ensure(s.ends_with(f.unit), "Wrong length unit");
    s.remove_suffix(f.unit.size());
    auto dot = s.find('.');
    auto whole = s.substr(0, dot);
    auto fraction = dot == s.npos ? std::string_view{} : s.substr(dot + 1);
    const std::size_t precision = f.unit == "mm" ? 6 : f.unit == "um" ? 3 : 0;
    ensure(!whole.empty() && (dot == s.npos || !fraction.empty()) && fraction.size() <= precision &&
               whole.find_first_not_of("0123456789") == s.npos &&
               fraction.find_first_not_of("0123456789") == s.npos,
           "Invalid length");
    std::string digits =
        std::string(whole) + std::string(fraction) + std::string(precision - fraction.size(), '0');
    Nm n{};
    ensure(std::from_chars(digits.data(), digits.data() + digits.size(), n).ec == std::errc{} &&
               n >= f.minimum && n <= f.maximum,
           "Length out of range");
    return n;
}
} // namespace

std::string board_sha256(const Board& board) {
    std::string bytes;
    for (const auto& [key, data] : rows(board))
        bytes += key + data + "\n";
    return input_sha256(bytes);
}

Board& Transaction::board() {
    if (!grants_.contains(Capability::WriteBoardTransactional) || !grants_.contains(Capability::ReadBoard)) {
        abort();
        throw std::invalid_argument("Board mutation denied");
    }
    return draft_.board;
}

Schematic& Transaction::schematic() {
    if (!grants_.contains(Capability::WriteSchematicTransactional) ||
        !grants_.contains(Capability::ReadSchematic)) {
        abort();
        throw std::invalid_argument("Schematic mutation denied");
    }
    return draft_.schematic;
}

Platform::Platform(Design initial, Verify verify_design) : verifier_(std::move(verify_design)) {
    rows(initial.board, &initial.schematic);
    verify(initial);
    history_.push_back({std::move(initial), {}, {}});
}

void Platform::verify(const Design& design) const {
    const auto& b = design.board;
    for (const auto& [key, p] : b.pads)
        ensure(p.width > 0 && p.height > 0 && b.footprints.contains(p.footprint) && b.nets.contains(p.net),
               "Invalid pad");
    for (const auto& [key, t] : b.tracks)
        ensure(t.width > 0 && t.start != t.end && b.nets.contains(t.net), "Invalid track");
    for (const auto& [key, a] : b.arcs)
        ensure(a.width > 0 && a.start != a.mid && a.end != a.mid && a.start != a.end && b.nets.contains(a.net),
               "Invalid arc");
    for (const auto& [key, v] : b.vias)
        ensure(v.diameter > v.drill && v.drill > 0 && b.nets.contains(v.net), "Invalid via");
    for (const auto& [key, z] : b.zones)
        ensure(b.nets.contains(z.net), "Invalid zone net");
    for (const auto* rules : {&b.rules, &design.schematic.rules})
        for (const auto& [key, r] : *rules)
            ensure(r.minimum >= 0, "Negative rule floor");
    ensure(verifier_ && verifier_(design), "Host verification failed");
}

void Platform::install(Manifest m, const Capabilities& approved) {
    ensure(!busy_ && valid(m.id), "Invalid manifest");
    for (auto c : m.requested)
        ensure(c >= ReadBoard && c <= RecordReplayScripts && approved.contains(c), "Denied capability");
    ensure(registry_.emplace(m.id, std::move(m.requested)).second, "Duplicate extension");
}

const Capabilities& Platform::require(const std::string& id, Capability c) const {
    auto it = registry_.find(id);
    ensure(it != registry_.end() && it->second.contains(c), "Undeclared capability");
    return it->second;
}

Board Platform::board(const std::string& id) const {
    require(id, ReadBoard);
    return history_.back().design.board;
}
Schematic Platform::schematic(const std::string& id) const {
    require(id, ReadSchematic);
    return history_.back().design.schematic;
}

void Platform::commit(const std::string& id, const Design& next, std::string commands) {
    // Copy at the trust boundary so no writable draft storage survives into history.
    history_.push_back({next, id, std::move(commands)});
}

void Platform::edit(const std::string& id, const Edit& action) {
    Guard guard(busy_);
    ensure(registry_.contains(id), "Unknown extension");
    Design next = history_.back().design;
    Transaction tx(next, registry_.at(id));
    action(tx);
    ensure(!tx.aborted_, "Transaction aborted");
    verify(next);
    commit(id, next, difference(history_.back().design, next));
}

void Platform::undo() {
    ensure(!busy_ && history_.size() > 1, "Cannot undo");
    history_.pop_back();
}

std::string Platform::recording(const std::string& id) const {
    require(id, RecordReplayScripts);
    std::string result = "hrscr\n";
    for (const auto& revision : history_)
        if (revision.owner == id) result += revision.commands;
    return result;
}

void Platform::replay(const std::string& id, std::string_view script) {
    Guard guard(busy_);
    const auto& grants = require(id, RecordReplayScripts);
    if (script == "hrscr\n") return;
    ensure(script.starts_with("hrscr\nbegin\n") && script.size() <= 16 * 1024 * 1024, "Invalid script header");
    script.remove_prefix(6);
    Design next = history_.back().design;
    Transaction tx(next, grants);
    std::istringstream lines{std::string(script)};
    std::string line, canonical;
    while (std::getline(lines, line)) {
        ensure(line == "begin", "Expected transaction");
        const Design before = next;
        while (std::getline(lines, line) && line != "end")
            execute(tx, line);
        ensure(line == "end", "Incomplete script");
        verify(next);
        canonical += difference(before, next);
    }
    ensure(canonical == script, "Noncanonical script");
    commit(id, next, std::move(canonical));
}

void Platform::register_minimum(const std::string& id, std::string name, MinimumCheck rule) {
    ensure(rule.floor > 0 && valid(rule.code) && valid(rule.message) && rule.measure >= Measure::TrackWidth &&
               rule.measure <= Measure::PadWidth && rule.severity >= Severity::Info &&
               rule.severity <= Severity::Error,
           "Invalid minimum check");
    register_drc(id, std::move(name), [rule = std::move(rule)](const Board& board) {
        std::vector<Finding> findings;
        auto inspect = [&](Nm value, Point witness) {
            if (value < rule.floor) findings.push_back({rule.code, rule.severity, rule.message, witness});
        };
        switch (rule.measure) {
        case Measure::TrackWidth:
            for (const auto& [key, t] : board.tracks)
                inspect(t.width, t.start);
            break;
        case Measure::ViaDrill:
            for (const auto& [key, v] : board.vias)
                inspect(v.drill, v.at);
            break;
        case Measure::PadWidth:
            for (const auto& [key, p] : board.pads)
                inspect(p.width, p.at);
            break;
        }
        return findings;
    });
}

void Platform::register_drc(const std::string& id, std::string name, Provider provider) {
    require(id, RegisterDrcProvider);
    require(id, ReadBoard);
    ensure(!busy_ && valid(name) && provider && providers_.emplace(name, std::move(provider)).second,
           "Invalid or duplicate provider");
}

std::vector<Finding> Platform::check(unsigned workers) const {
    Guard guard(busy_);
    ensure(workers > 0, "Invalid worker count");
    std::vector<Finding> result;
    const auto& board_view = history_.back().design.board;
    auto it = providers_.begin();
    while (it != providers_.end()) {
        std::vector<std::future<std::vector<Finding>>> batch;
        for (unsigned i = 0; i < std::min(workers, 32U) && it != providers_.end(); ++i, ++it) {
            batch.push_back(std::async(workers == 1 ? std::launch::deferred : std::launch::async, it->second,
                                       std::cref(board_view)));
        }
        for (auto& task : batch) {
            for (auto& finding : task.get()) {
                ensure(valid(finding.code) && valid(finding.message) && finding.severity >= Severity::Info &&
                           finding.severity <= Severity::Error,
                       "Invalid finding");
                result.push_back(std::move(finding));
            }
        }
    }
    auto key = [](const Finding& f) {
        return std::tie(f.code, f.severity, f.witness.x, f.witness.y, f.message);
    };
    std::sort(result.begin(), result.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });
    return result;
}

void Platform::register_wizard(const std::string& id, std::string name, Form form, Generator generate_board) {
    require(id, RegisterUiWizard);
    ensure(!busy_ && valid(name) && generate_board && !form.empty(), "Invalid wizard");
    std::set<std::string> seen;
    for (const auto& f : form) {
        ensure(valid(f.name) && seen.insert(f.name).second && f.kind >= Kind::Length &&
                   f.kind <= Kind::Checkbox,
               "Invalid field");
        if (f.kind == Kind::Length) {
            ensure(length_unit(f.unit) && f.minimum >= 0 && f.maximum >= f.minimum && f.choices.empty(),
                   "Invalid length schema");
        } else {
            ensure(f.unit.empty() && !f.minimum && !f.maximum &&
                       (f.kind == Kind::Choice) == !f.choices.empty() &&
                       std::all_of(f.choices.begin(), f.choices.end(), valid),
                   "Invalid choice schema");
        }
    }
    ensure(
        wizards_.emplace(std::make_pair(id, name), Wizard{std::move(form), std::move(generate_board)}).second,
        "Duplicate wizard");
}

Form Platform::form(const std::string& id, const std::string& name) const {
    require(id, RegisterUiWizard);
    return wizards_.at({id, name}).form;
}

void Platform::register_waveguide(const std::string& id, std::string name, std::string signal,
                                  std::string ground) {
    ensure(valid(signal) && valid(ground) && signal != ground, "Invalid waveguide nets");
    Form schema{{"width", Kind::Length, "mm", 1, 10000000, {}},
                {"length", Kind::Length, "mm", 1, 1000000000, {}},
                {"pitch", Kind::Length, "mm", 400001, 1000000000, {}},
                {"layer", Kind::Choice, "", 0, 0, {"top", "bottom"}},
                {"launch", Kind::Boolean, "", 0, 0, {}},
                {"fence", Kind::Checkbox, "", 0, 0, {}}};
    register_wizard(id, name, std::move(schema), [name, signal, ground](Board& b, const Values& values) {
        const auto width = std::get<Nm>(values.at("width"));
        const auto span = std::get<Nm>(values.at("length"));
        const auto pitch = std::get<Nm>(values.at("pitch"));
        const auto& layer = std::get<std::string>(values.at("layer"));
        ensure(b.tracks.emplace(name, Track{{0, 0}, {span, 0}, width, signal, layer}).second,
               "Track already exists");
        if (std::get<bool>(values.at("launch"))) {
            ensure(b.footprints.emplace(name, Footprint{{0, 0}, name}).second &&
                       b.pads.emplace(name, Pad{{0, 0}, width, width, name, signal}).second,
                   "Launch already exists");
        }
        // Fixed 0.4 mm pads, 0.2 mm drills and 0.3 mm nominal edge gap.
        if (std::get<bool>(values.at("fence"))) {
            const Nm offset = (width + 1) / 2 + 500000;
            for (Nm x = 0; x <= span; x += pitch) {
                for (Nm y : {-offset, offset}) {
                    auto key = name + ":" + std::to_string(x) + ":" + std::to_string(y);
                    ensure(b.vias.emplace(key, Via{{x, y}, 400000, 200000, ground}).second,
                           "Via already exists");
                }
            }
        }
    });
}

Board Platform::generate(const std::string& id, const std::string& name, const Inputs& inputs) {
    require(id, RegisterUiWizard);
    const auto& wizard = wizards_.at({id, name});
    ensure(inputs.size() == wizard.form.size(), "Wrong field count");
    Values values;
    for (const auto& f : wizard.form) {
        const auto& raw = inputs.at(f.name);
        if (f.kind == Kind::Length)
            values[f.name] = length(raw, f);
        else if (f.kind == Kind::Choice) {
            ensure(f.choices.contains(raw), "Invalid choice");
            values[f.name] = raw;
        } else {
            ensure(raw == "true" || raw == "false", "Invalid boolean");
            values[f.name] = raw == "true";
        }
    }
    auto draft = board(id);
    wizard.generate(draft, values);
    return draft;
}

Board Platform::preview(const std::string& id, const std::string& name, const Inputs& inputs) {
    Guard guard(busy_);
    Design draft{generate(id, name, inputs), history_.back().design.schematic};
    rows(draft.board);
    verify(draft);
    return draft.board;
}

void Platform::apply(const std::string& id, const std::string& name, const Inputs& inputs) {
    edit(id, [&](Transaction& tx) {
        auto& target = tx.board();
        target = generate(id, name, inputs);
    });
}

} // namespace kr::cad
