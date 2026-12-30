// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/component_rules.hpp"
#include "kr/kicad_pcb.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <limits>

namespace kr {
namespace {
using namespace rule_json;
using Action = ComponentAction;
using Topology = ComponentTopology;
using Status = EnforcementStatus;
using Nm = std::int64_t;
using Strings = std::vector<std::string>;
const Strings actions{"PlacementPull", "KeepoutZone", "RoutingConstraint", "AdvisoryCheck"};
const Strings topologies{"Direct", "ShuntCap", "Protection", "Series", "Differential", "Fuse"};
const Strings statuses{"Applied",
                       "SatisfiedByBoard",
                       "AdvisoryOnly",
                       "AbstainedLowConfidence",
                       "AbstainedMissingStackup",
                       "AbstainedUnsupportedEnforcer",
                       "AbstainedDisabled",
                       "AbstainedProjectFloorStricter"};

[[noreturn]] void unknown(const std::string& key, const Strings& choices) {
    // Levenshtein distance, lexicographic tie break, one row of storage.
    std::pair<std::size_t, std::string> best{std::string::npos, {}};
    for (const auto& s : choices) {
        std::vector<std::size_t> d(s.size() + 1);
        std::iota(d.begin(), d.end(), 0);
        for (char c : key) {
            auto diag = d[0]++;
            for (std::size_t j = 1; j < d.size(); ++j) {
                auto old = d[j];
                d[j] = std::min({old + 1, d[j - 1] + 1, diag + (c != s[j - 1])});
                diag = old;
            }
        }
        best = std::min(best, std::pair{d.back(), s});
    }
    throw std::invalid_argument("unknown '" + key + "', did you mean '" + best.second + "'?");
}
void keys(const Value& v, const Strings& allowed) {
    if (v.kind != Kind::Object) throw std::invalid_argument("expected object");
    for (const auto& [k, x] : v.obj_val)
        if (std::find(allowed.begin(), allowed.end(), k) == allowed.end()) unknown(k, allowed);
}
Nm number(const Value& v, const char* name, Nm lo = 0, Nm hi = 1'000'000'000'000) {
    const auto& n = get(v, name, Kind::Number);
    if (!n.is_int || n.int_val < lo || n.int_val > hi)
        throw std::invalid_argument(std::string("out of range: ") + name);
    return n.int_val;
}
Value document(std::string_view json, const Strings& allowed) {
    Value v;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(v, error)) throw std::invalid_argument(error);
    keys(v, allowed);
    number(v, "schema_version", 1, 1);
    return v;
}
template <class Enum> Enum parse_enum(const std::string& s, const Strings& values) {
    auto it = std::find(values.begin(), values.end(), s);
    if (it == values.end()) unknown(s, values);
    return static_cast<Enum>(it - values.begin());
}
bool weaker(const ComponentRule& rule, Nm candidate, Nm policy) {
    return rule.minimum ? candidate < policy : candidate > policy;
}
void require_unique(bool ok) {
    if (!ok) throw std::invalid_argument("duplicate or conflicting component override");
}
} // namespace

ComponentRulePack builtin_component_rules() {
    // Limits are conservative starting profiles for review, not values mandated
    // by the references. Insulation needs a project-specific safety assessment.
    const std::string usb = "USB 2.0 specification, chapter 7 (electrical)";
    const std::string esd = "IEC 61000-4-2 (electrostatic discharge immunity)";
    const std::string crystal = "ST AN2867 (oscillator design and PCB layout)";
    const std::string power = "TI SNVA054 (switching power supply layout)";
    const std::string analog = "Analog Devices MT-101 (decoupling techniques)";
    ComponentRulePack pack;
    auto add = [&](std::string id, std::string category, std::string role, std::string citation,
                   ComponentPredicates predicates, Action action, std::string metric, Nm limit,
                   bool minimum = false, bool stackup = false, bool advisory = false) {
        ComponentRule r{id,     category, role,    citation, metric, predicates,
                        action, limit,    minimum, advisory, stackup};
        r.precedence = minimum ? 100 : 50;
        pack.push_back(r);
    };
    using T = Topology;
    using A = Action;
    add("usb.esd", "usb", "usb", usb + " / " + esd, {"J", "USB", "D+", "", "D-", T::Protection},
        A::PlacementPull, "first_device_path", 3'000'000);
    add("usb.pair", "usb", "usb", usb, {"J", "USB", "D+", "", "D-", T::Differential}, A::RoutingConstraint,
        "pair_skew", 500'000, false, true);
    add("xtal.loads", "timing", "crystal", crystal, {"Y", "CRYSTAL", "1", "", "2", T::ShuntCap},
        A::PlacementPull, "pin_distance", 2'000'000);
    add("xtal.guard", "timing", "crystal", crystal, {"Y", "CRYSTAL", "1", "", "2", T::Direct}, A::KeepoutZone,
        "guard_clearance", 500'000, true);
    add("osc.guard", "timing", "oscillator", crystal, {"Y", "OSC", "OUT", "", "", T::Direct}, A::KeepoutZone,
        "guard_clearance", 500'000, true);
    add("osc.load", "timing", "oscillator", crystal, {"Y", "OSC", "OUT", "", "", T::ShuntCap},
        A::AdvisoryCheck, "pin_distance", 2'000'000, false, false, true);
    for (const auto& role : {std::string("buck"), std::string("ldo")}) {
        for (const auto& pin : {"VIN", "VOUT"}) {
            add(role + (std::string_view(pin) == "VIN" ? ".input" : ".output"), "power", role,
                role == "buck" ? power : analog, {"U", role, pin, "", "", T::ShuntCap}, A::PlacementPull,
                "pin_distance", 1'500'000);
        }
    }
    add("buck.loop", "power", "buck", power, {"U", "BUCK", "VIN", "", "", T::ShuntCap}, A::RoutingConstraint,
        "hot_loop_perimeter", 8'000'000);
    add("input.tvs", "protection", "input", esd, {"J", "POWER", "1", "", "", T::Protection}, A::PlacementPull,
        "first_device_path", 4'000'000);
    add("input.fuse", "protection", "mains", "IEC 60127-1 (miniature fuses)",
        {"J", "MAINS", "L", "", "", T::Fuse}, A::PlacementPull, "first_device_path", 5'000'000);
    add("mains.creepage", "safety", "mains", "IEC 60664-1 (insulation coordination)",
        {"J", "MAINS", "L", "", "N", T::Direct}, A::KeepoutZone, "creepage", 6'000'000, true, false, true);
    add("reset.filter", "control", "controller", "ST AN4488 (reset and hardware design)",
        {"U", "", "RESET", "", "", T::ShuntCap}, A::AdvisoryCheck, "pin_distance", 2'000'000, false, false,
        true);
    add("adc.reference", "analog", "controller", analog, {"U", "", "VREF", "", "", T::ShuntCap},
        A::PlacementPull, "pin_distance", 1'000'000);
    add("clock.source", "timing", "controller", "TI SCAA082 (high-speed layout)",
        {"U", "", "CLKOUT", "", "", T::Series}, A::PlacementPull, "pin_distance", 3'000'000);
    return pack;
}

ComponentRulePack load_component_rules(std::string_view json) {
    auto root = document(json, {"schema_version", "rules"});
    ComponentRulePack pack;
    std::set<std::string> ids;
    for (const auto& v : get(root, "rules", Kind::Array).arr_val) {
        keys(v, {"rule_id", "version", "category", "role", "citation", "metric", "predicates", "action",
                 "limit_nm", "minimum", "advisory_only", "requires_stackup", "precedence",
                 "confidence_threshold_suggest", "confidence_threshold_apply"});
        ComponentRule r;
        r.rule_id = text(v, "rule_id");
        if (!ids.insert(r.rule_id).second) throw std::invalid_argument("duplicate rule_id");
        r.version = static_cast<int>(number(v, "version", 1, 1'000'000));
        r.category = text(v, "category");
        r.role = text(v, "role");
        r.citation = text(v, "citation");
        r.metric = text(v, "metric");
        r.action = parse_enum<Action>(text(v, "action"), actions);
        r.limit_nm = number(v, "limit_nm");
        r.minimum = get(v, "minimum", Kind::Bool).bool_val;
        r.advisory_only = get(v, "advisory_only", Kind::Bool).bool_val;
        r.requires_stackup = get(v, "requires_stackup", Kind::Bool).bool_val;
        r.precedence = static_cast<int>(number(v, "precedence", 0, 1'000'000));
        r.confidence_threshold_suggest = static_cast<int>(number(v, "confidence_threshold_suggest", 0, 100));
        r.confidence_threshold_apply =
            static_cast<int>(number(v, "confidence_threshold_apply", r.confidence_threshold_suggest, 100));
        const auto& p = get(v, "predicates", Kind::Object);
        keys(p, {"refdes", "value", "pin", "net", "second_pin", "topology"});
        auto optional_text = [&](const char* k) {
            return p.obj_val.contains(k) ? text(p, k) : std::string{};
        };
        r.predicates = {text(p, "refdes"),           optional_text("value"),
                        optional_text("pin"),        optional_text("net"),
                        optional_text("second_pin"), parse_enum<Topology>(text(p, "topology"), topologies)};
        if (r.predicates.pin.empty() && r.predicates.net.empty())
            throw std::invalid_argument("missing pin or net predicate");
        pack.push_back(r);
    }
    return pack;
}

ComponentOverrides load_component_overrides(std::string_view json, const ComponentRulePack& rules,
                                            const ComponentLimits& project) {
    auto root = document(json, {"schema_version", "assert", "deny", "disable", "set", "cap_pin_bind"});
    ComponentOverrides out;
    Strings ids, roles;
    for (const auto& r : rules) {
        ids.push_back(r.rule_id);
        roles.push_back(r.role);
    }
    auto rule = [&](const std::string& id) -> const ComponentRule& {
        auto it = std::find_if(rules.begin(), rules.end(), [&](const auto& r) { return r.rule_id == id; });
        if (it == rules.end()) unknown(id, ids);
        return *it;
    };
    const std::vector<Value> empty;
    auto list = [&](const char* k) -> const std::vector<Value>& {
        return root.obj_val.contains(k) ? get(root, k, Kind::Array).arr_val : empty;
    };
    for (const auto& k : {"assert", "deny"}) {
        for (const auto& v : list(k)) {
            keys(v, {"refdes", "role"});
            auto ref = text(v, "refdes"), role = text(v, "role");
            if (std::find(roles.begin(), roles.end(), role) == roles.end()) unknown(role, roles);
            if (std::string_view(k) == "assert")
                require_unique(out.asserted.emplace(ref, role).second);
            else {
                require_unique(!out.asserted.contains(ref) || out.asserted.at(ref) != role);
                require_unique(out.denied.emplace(ref, role).second);
            }
        }
    }
    for (const auto& v : list("disable"))
        require_unique(out.disabled.insert(rule(text(v)).rule_id).second);
    for (const auto& v : list("set")) {
        keys(v, {"rule_id", "limit_nm"});
        const auto& r = rule(text(v, "rule_id"));
        auto limit = number(v, "limit_nm");
        require_unique(!out.disabled.contains(r.rule_id) && out.limits.emplace(r.rule_id, limit).second);
        if (project.contains(r.rule_id) && weaker(r, limit, project.at(r.rule_id)))
            throw std::invalid_argument("override weakens project limit");
    }
    std::set<std::string> caps;
    for (const auto& v : list("cap_pin_bind")) {
        keys(v, {"cap", "ic", "pin"});
        auto cap = text(v, "cap"), ic = text(v, "ic"), pin = text(v, "pin");
        require_unique(cap != ic && caps.insert(cap).second &&
                       out.cap_pin_bind.emplace(std::pair{ic, pin}, cap).second);
    }
    return out;
}

namespace {
using Footprint = KiCadFootprint;
using Pin = KiCadPad;
using Point = std::pair<Nm, Nm>;
using Endpoint = std::pair<const Footprint*, const Pin*>;
using NetIndex = std::map<std::string, std::vector<Endpoint>>;

std::string upper(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}
Point point(Vec2 v) {
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || std::abs(v.x) > 1e9 || std::abs(v.y) > 1e9)
        throw std::invalid_argument("invalid board coordinate");
    return {std::llround(v.x * 1000), std::llround(v.y * 1000)};
}
Nm distance_nm(Point a, Point b) {
    double dx = static_cast<double>(a.first - b.first), dy = static_cast<double>(a.second - b.second);
    return std::llround(std::sqrt(dx * dx + dy * dy));
}

// Follow a unique chain of single-layer segment endpoints from the connector.
// A branch, detour through another pin, or incomplete route cannot establish
// first-device ordering. Never infer order merely from proximity.
std::optional<Nm> path_length(const KiCadPcb& pcb, const NetIndex& nets, Endpoint start, Endpoint end,
                              bool& intervening) {
    const auto& net = start.second->net_name;
    for (const auto& v : pcb.vias)
        if (v.net_name == net) return {};
    for (const auto& a : pcb.arcs)
        if (a.net_name == net) return {};
    std::map<Point, std::vector<Point>> edges;
    for (const auto& s : pcb.segments)
        if (s.net_name == net) {
            if (s.layer != start.first->layer) return {};
            auto a = point(s.start_um), b = point(s.end_um);
            edges[a].push_back(b);
            edges[b].push_back(a);
        }
    auto here = point(start.second->position_um), goal = point(end.second->position_um);
    if (start.first->layer != end.first->layer || here == goal) return {};
    // A pin on an unsplit segment or a branch can invalidate an ordering
    // proof. Defer those cases to the board analysis callback.
    for (const auto& [part, pin] : nets.at(net))
        if (!edges.contains(point(pin->position_um))) return {};
    std::set<Point> visited;
    Nm length = 0;
    while (here != goal) {
        if (!visited.insert(here).second) return {};
        std::optional<Point> next;
        for (auto p : edges[here])
            if (!visited.contains(p)) {
                if (next) return {};
                next = p;
            }
        if (!next) return {};
        for (const auto& [fp, p] : nets.at(net))
            if (p != start.second && p != end.second && point(p->position_um) == *next) intervening = true;
        const auto step = distance_nm(here, *next);
        if (length > std::numeric_limits<Nm>::max() / 4 - step) return {};
        length += step;
        here = *next;
    }
    return length;
}

bool peer_matches(const Footprint& fp, const ComponentRule& r) {
    const auto& ref = fp.reference;
    const auto value = upper(fp.value);
    switch (r.predicates.topology) {
    case Topology::ShuntCap:
        return ref.starts_with('C') && fp.pads.size() == 2;
    case Topology::Differential:
        return value.find("ESD") == std::string::npos && value.find("TVS") == std::string::npos;
    case Topology::Protection:
        return value.find("ESD") != std::string::npos || value.find("TVS") != std::string::npos;
    case Topology::Series:
        return ref.starts_with('R') && fp.pads.size() == 2;
    case Topology::Fuse:
        return ref.starts_with('F') && fp.pads.size() == 2;
    default:
        return true;
    }
}

struct Detection {
    ComponentLedgerRow row;
    std::vector<std::pair<Endpoint, Endpoint>> links;
    bool complete = true;
    bool disabled = false;
    bool stricter = false;
};

void bind_pins(Detection& d, const Footprint& fp, const ComponentRule& r, const NetIndex& nets,
               const ComponentOverrides& overrides, const std::string& function, const std::string& net) {
    auto& row = d.row;
    const auto topology = r.predicates.topology;
    std::vector<const Pin*> pins;
    for (const auto& p : fp.pads) {
        if (!function.empty() && p.pin_function != function && p.pad_number != function) continue;
        if (!net.empty() && p.net_name != net) continue;
        pins.push_back(&p);
    }
    if (pins.size() != 1 || pins.front()->net_name.empty() || pins.front()->pad_number.empty()) {
        d.complete = false;
        row.detection_evidence.push_back("missing or ambiguous pin " + function);
        return;
    }
    const Pin* pin = pins.front();
    const auto& signal = pin->net_name;
    if (!row.bound_objects.empty() && row.bound_objects.front().net == signal) d.complete = false;
    row.bound_objects.push_back({fp.reference, pin->pad_number, signal});
    row.detection_evidence.push_back("pin=" + pin->pad_number + " function=" + pin->pin_function +
                                     " net=" + signal);
    if (topology == Topology::Direct) return;
    auto explicit_cap = overrides.cap_pin_bind.find({fp.reference, pin->pad_number});
    bool bound = topology == Topology::ShuntCap && explicit_cap != overrides.cap_pin_bind.end();
    std::vector<Endpoint> peers;
    for (auto [other, p] : nets.at(signal)) {
        if (other == &fp || !peer_matches(*other, r)) continue;
        if (bound && other->reference != explicit_cap->second) continue;
        if (topology == Topology::ShuntCap || topology == Topology::Series || topology == Topology::Fuse) {
            const auto& mate = &other->pads.front() == p ? other->pads.back() : other->pads.front();
            if (mate.net_name.empty() || mate.net_name == signal) continue;
            if (topology == Topology::ShuntCap && upper(mate.net_name) != "GND") continue;
        }
        peers.emplace_back(other, p);
    }
    if (bound) {
        row.override_applied = true;
        row.detection_evidence.push_back("cap_pin_bind=" + explicit_cap->second);
    }
    if (peers.size() != 1 || peers.front().second->pad_number.empty()) {
        d.complete = false;
        row.detection_evidence.push_back("missing or ambiguous peer on " + signal);
        return;
    }
    auto [other, p] = peers.front();
    row.bound_objects.push_back({other->reference, p->pad_number, signal});
    row.detection_evidence.push_back(topologies.at(static_cast<unsigned>(topology)) + "=" + other->reference +
                                     "." + p->pad_number);
    d.links.push_back({{&fp, pin}, peers.front()});
}

// Perimeter model for a two-terminal input bypass loop: both routed legs
// and the two pin-to-pin spans inside the packages. Multiple ground pins
// require a return-path solver and are deliberately left unmeasured here.
std::optional<Nm> loop_perimeter(const KiCadPcb& pcb, const NetIndex& nets, Endpoint ic, Endpoint cap,
                                 ComponentLedgerRow& row) {
    auto ground = [](const Footprint& part) -> const Pin* {
        const Pin* result = nullptr;
        for (const auto& pin : part.pads)
            if (upper(pin.net_name) == "GND") {
                if (result || pin.pad_number.empty()) return nullptr;
                result = &pin;
            }
        return result;
    };
    auto a = ground(*ic.first), b = ground(*cap.first);
    if (!a || !b || a->net_name != b->net_name) return {};
    row.bound_objects.push_back({ic.first->reference, a->pad_number, a->net_name});
    row.bound_objects.push_back({cap.first->reference, b->pad_number, b->net_name});
    bool intermediate = false;
    auto supply = path_length(pcb, nets, ic, cap, intermediate);
    auto back = path_length(pcb, nets, {ic.first, a}, {cap.first, b}, intermediate);
    if (!supply || !back || intermediate) return {};
    return *supply + *back + distance_nm(point(a->position_um), point(ic.second->position_um)) +
           distance_nm(point(b->position_um), point(cap.second->position_um));
}

std::optional<Nm> measure_board(const KiCadPcb& pcb, const NetIndex& nets, Detection& d, bool& wrong_order) {
    const auto& metric = d.row.metric;
    if (d.links.empty()) return {};
    std::vector<Nm> lengths;
    for (auto [from, to] : d.links) {
        if (metric == "hot_loop_perimeter" && d.links.size() == 1)
            return loop_perimeter(pcb, nets, from, to, d.row);
        if (metric == "pin_distance")
            lengths.push_back(distance_nm(point(from.second->position_um), point(to.second->position_um)));
        else if (metric == "first_device_path" || metric == "pair_skew") {
            bool intervening = false;
            auto length = path_length(pcb, nets, from, to, intervening);
            if (intervening && metric == "first_device_path") {
                wrong_order = true;
                d.row.detection_evidence.push_back("intervening device on " + from.second->net_name);
            }
            if (!length) return {};
            lengths.push_back(*length);
        } else
            return {};
    }
    if (metric == "pair_skew") {
        if (lengths.size() != 2) return {};
        return std::abs(lengths[0] - lengths[1]);
    }
    return *std::max_element(lengths.begin(), lengths.end());
}

bool candidate(const Footprint& fp, const ComponentRule& r, bool asserted) {
    const auto& p = r.predicates;
    if (asserted) return true;
    if (!fp.reference.starts_with(p.refdes)) return false;
    if (!p.value.empty()) return upper(fp.value).find(upper(p.value)) != std::string::npos;
    return std::any_of(fp.pads.begin(), fp.pads.end(), [&](const auto& pad) {
        return (p.pin.empty() || pad.pin_function == p.pin || pad.pad_number == p.pin) &&
               (p.net.empty() || pad.net_name == p.net);
    });
}

void enforce(Detection& d, const ComponentRule& r, const ComponentRuleOptions& opts) {
    auto& row = d.row;
    if (d.disabled)
        row.enforcement_status = Status::AbstainedDisabled;
    else if (!d.complete || row.confidence < r.confidence_threshold_apply)
        row.enforcement_status = Status::AbstainedLowConfidence;
    else if (d.stricter)
        row.enforcement_status = Status::AbstainedProjectFloorStricter;
    else if (r.advisory_only || r.action == Action::AdvisoryCheck)
        row.enforcement_status = Status::AdvisoryOnly;
    else if (row.independent_measurement.verdict == ComponentVerdict::Pass)
        row.enforcement_status = Status::SatisfiedByBoard;
    else if (opts.report_only)
        row.enforcement_status = Status::AdvisoryOnly;
    else {
        row.enforcement_status = Status::AbstainedUnsupportedEnforcer;
        if (!opts.engine) return;
        auto id = opts.engine->install(row);
        if (id.empty() || opts.engine->lookup(id) != static_cast<const ComponentConstraint&>(row)) return;
        row.installed_constraint_id = id;
        row.enforcement_status = Status::Applied;
    }
}
} // namespace

ComponentLedger evaluate_component_rules(const KiCadPcb& pcb, const ComponentRulePack& rules,
                                         const ComponentRuleOptions& opts) {
    const auto& o = opts.overrides;
    NetIndex nets;
    std::map<std::string, const Footprint*> parts;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference.empty() || !parts.emplace(fp.reference, &fp).second)
            throw std::invalid_argument("missing or duplicate refdes");
        for (const auto& pin : fp.pads)
            if (!pin.net_name.empty()) nets[pin.net_name].emplace_back(&fp, &pin);
    }
    for (const auto& [key, cap] : o.cap_pin_bind) {
        const auto& [ic, pin] = key;
        if (!parts.contains(ic) || !parts.contains(cap))
            throw std::invalid_argument("unknown capacitor binding");
        const auto& pins = parts.at(ic)->pads;
        auto src = std::find_if(pins.begin(), pins.end(), [&](const auto& p) { return p.pad_number == pin; });
        const auto& pads = parts.at(cap)->pads;
        if (src == pins.end() || src->net_name.empty() || pads.size() != 2 || !cap.starts_with('C') ||
            !std::any_of(pads.begin(), pads.end(),
                         [&](const auto& p) { return p.net_name == src->net_name; }) ||
            !std::any_of(pads.begin(), pads.end(), [](const auto& p) { return upper(p.net_name) == "GND"; }))
            throw std::invalid_argument("invalid capacitor binding");
    }
    std::vector<const ComponentRule*> ordered;
    for (const auto& r : rules)
        ordered.push_back(&r);
    std::sort(ordered.begin(), ordered.end(), [](auto a, auto b) {
        if (a->precedence != b->precedence) return a->precedence > b->precedence;
        return a->rule_id < b->rule_id;
    });
    ComponentLedger ledger;
    for (const auto& [ref, fp] : parts) {
        auto assertion = o.asserted.find(ref);
        std::set<std::string> roles;
        std::vector<std::pair<const ComponentRule*, Detection>> detections;
        for (const auto* rule : ordered) {
            const auto& r = *rule;
            bool asserted = assertion != o.asserted.end() && assertion->second == r.role;
            if (!candidate(*fp, r, asserted)) continue;
            Detection d;
            auto& row = d.row;
            const auto& id = r.rule_id;
            row.rule_id = id;
            row.version = r.version;
            row.refdes = ref;
            row.role = r.role;
            row.category = r.category;
            row.citation = r.citation;
            row.metric = r.metric;
            row.minimum = r.minimum;
            row.requested_action = r.action;
            row.limit_nm = o.limits.contains(id) ? o.limits.at(id) : r.limit_nm;
            d.disabled = o.disabled.contains(id) || o.denied.contains({ref, r.role}) ||
                         (assertion != o.asserted.end() && !asserted);
            row.override_applied = d.disabled || asserted || o.limits.contains(id);
            row.detection_evidence = {"refdes=" + ref, "value=" + fp->value};
            if (asserted) row.detection_evidence.push_back("assert=" + r.role);
            if (opts.project_limits.contains(id) && weaker(r, row.limit_nm, opts.project_limits.at(id))) {
                row.limit_nm = opts.project_limits.at(id);
                d.stricter = true;
            }
            bind_pins(d, *fp, r, nets, o, r.predicates.pin, r.predicates.net);
            if (!r.predicates.second_pin.empty()) bind_pins(d, *fp, r, nets, o, r.predicates.second_pin, "");
            if (!d.disabled && d.complete) roles.insert(r.role);
            detections.emplace_back(rule, std::move(d));
        }
        for (auto& [rule, d] : detections) {
            auto& row = d.row;
            if (roles.size() > 1) {
                d.complete = false;
                row.detection_evidence.push_back("ambiguous role");
            }
            // Value substrings provide weaker evidence than exact markings.
            const auto& value = rule->predicates.value;
            const bool substring =
                !value.empty() && upper(fp->value) != upper(value) && assertion == o.asserted.end();
            row.confidence = !d.complete ? 50 : (substring ? 90 : 100);
            row.suggested = !d.disabled && row.confidence >= rule->confidence_threshold_suggest;
            const bool missing = rule->requires_stackup && !pcb.stackup.has_stackup;
            if (d.complete && !missing) {
                auto& m = row.independent_measurement;
                bool wrong_order = false;
                m.measured_nm = measure_board(pcb, nets, d, wrong_order);
                if (!m.measured_nm && opts.measure) m.measured_nm = opts.measure(pcb, row);
                if (m.measured_nm) {
                    if (*m.measured_nm < 0) throw std::invalid_argument("negative measurement");
                    m.verdict = weaker(*rule, *m.measured_nm, row.limit_nm) ? ComponentVerdict::Fail
                                                                            : ComponentVerdict::Pass;
                }
                if (wrong_order) m.verdict = ComponentVerdict::Fail;
            }
            if (missing && !d.disabled && d.complete && !d.stricter)
                row.enforcement_status = Status::AbstainedMissingStackup;
            else
                enforce(d, *rule, opts);
            ledger.push_back(std::move(row));
        }
    }
    // An installer may replace an earlier constraint. Recheck the final state.
    for (auto& row : ledger)
        if (row.enforcement_status == Status::Applied && opts.engine->lookup(row.installed_constraint_id) !=
                                                             static_cast<const ComponentConstraint&>(row)) {
            row.installed_constraint_id.clear();
            row.enforcement_status = Status::AbstainedUnsupportedEnforcer;
        }
    return ledger;
}

namespace {
std::string quote(const std::string& s) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}
template <class Range, class Render> std::string array_json(const Range& values, Render render) {
    std::string out = "[";
    for (const auto& v : values) {
        if (out.size() > 1) out += ',';
        out += render(v);
    }
    out += ']';
    return out;
}
} // namespace

std::string component_intent_json(const ComponentLedger& rows) {
    using std::to_string;
    auto boolean = [](bool b) { return std::string(b ? "true" : "false"); };
    auto object = [](const ComponentObject& p) {
        return "{\"refdes\":" + quote(p.refdes) + ",\"pin\":" + quote(p.pin) + ",\"net\":" + quote(p.net) +
               "}";
    };
    auto record = [&](const ComponentLedgerRow& r) {
        const auto& m = r.independent_measurement;
        const char* verdict = m.verdict == ComponentVerdict::Pass   ? "pass"
                              : m.verdict == ComponentVerdict::Fail ? "fail"
                                                                    : "unknown";
        return "{\"rule_id\":" + quote(r.rule_id) + ",\"version\":" + to_string(r.version) +
               ",\"refdes\":" + quote(r.refdes) + ",\"category\":" + quote(r.category) +
               ",\"role\":" + quote(r.role) + ",\"citation\":" + quote(r.citation) +
               ",\"detection_evidence\":" + array_json(r.detection_evidence, quote) +
               ",\"bound_objects\":" + array_json(r.bound_objects, object) +
               ",\"confidence\":" + to_string(r.confidence) + ",\"suggested\":" + boolean(r.suggested) +
               ",\"override_applied\":" + boolean(r.override_applied) +
               ",\"requested_action\":" + quote(actions.at(static_cast<unsigned>(r.requested_action))) +
               ",\"enforcement_status\":" + quote(statuses.at(static_cast<unsigned>(r.enforcement_status))) +
               ",\"installed_constraint_id\":" + quote(r.installed_constraint_id) +
               ",\"independent_measurement\":{\"metric\":" + quote(r.metric) +
               ",\"minimum\":" + boolean(r.minimum) + ",\"limit_nm\":" + to_string(r.limit_nm) +
               ",\"measured_nm\":" + (m.measured_nm ? to_string(*m.measured_nm) : "null") +
               ",\"verdict\":" + quote(verdict) + "}}";
    };
    return "{\"schema_version\":1,\"component_rules\":" + array_json(rows, record) + "}\n";
}
} // namespace kr
