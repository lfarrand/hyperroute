// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/connector_pin_function_audit.hpp"

#include "kr/part_data.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <set>
#include <sstream>

namespace kr::pin_audit {
namespace {

using std::to_string;
using Wide = std::int64_t;

bool blank(const std::string& s) { return s.find_first_not_of(" \t\r\n\v\f") == std::string::npos; }

Check missing(std::string why) {
    constexpr auto kMissingCode = "pincheck.unassessed";
    return {Verdict::Unassessed, kMissingCode, std::move(why)};
}

Check result(bool fault, const char* code, std::string evidence) {
    return {fault ? Verdict::Fault : Verdict::Pass, fault ? code : "", std::move(evidence)};
}

constexpr auto kMateCode = "pincheck.wrong_mate";
constexpr auto kWiringCode = "pincheck.wiring";
constexpr auto kOrderCode = "pincheck.order";
constexpr auto kValueCode = "pincheck.capacitance";

// This bound keeps differences, reflections and sums inside a signed int.
bool valid(Point p) {
    constexpr int limit = 10'000'000;
    return p.x_um >= -limit && p.x_um <= limit && p.y_um >= -limit && p.y_um <= limit;
}

bool valid_box(Box b) {
    return valid(b.low) && valid(b.high) && b.low.x_um < b.high.x_um && b.low.y_um < b.high.y_um;
}

bool inside(Point p, Box b) {
    return b.low.x_um <= p.x_um && p.x_um <= b.high.x_um && b.low.y_um <= p.y_um && p.y_um <= b.high.y_um;
}

bool overlaps(Box a, Box b) {
    return a.low.x_um < b.high.x_um && a.high.x_um > b.low.x_um && a.low.y_um < b.high.y_um &&
           a.high.y_um > b.low.y_um;
}

std::string pins(const Face& face) {
    std::string s = face.ref;
    for (const auto& c : face.contacts)
        s += " " + c.pin;
    return s;
}

bool keyed(const Geometry& g) { return !g.tabs.empty() || !g.slots.empty(); }

bool valid_orientation(Orientation o) { return o >= Orientation::Straight && o <= Orientation::MirrorY; }

bool complete(const Face& face) {
    if (blank(face.ref) || blank(face.interface_id) || face.family <= Family::Unknown || face.family > Family::UsbC ||
        face.pitch_um.value_or(0) <= 0 || !face.geometry || face.contacts.empty())
        return false;
    const auto& g = *face.geometry;
    if (!valid_box(g.body) || g.possible.empty() || !std::ranges::all_of(g.possible, valid_orientation) ||
        !std::ranges::all_of(g.walls, valid_box) || !std::ranges::all_of(g.tabs, valid_box) ||
        !std::ranges::all_of(g.slots, valid_box) || (face.family == Family::ShroudedKeyed && !keyed(g)))
        return false;
    std::set<std::string> ids;
    std::set<std::pair<int, int>> positions;
    for (const auto& c : face.contacts) {
        if (blank(c.pin) || !ids.insert(c.pin).second || !c.centre || !inside(*c.centre, g.body) ||
            !positions.emplace(c.centre->x_um, c.centre->y_um).second)
            return false;
    }
    return true;
}

Point orient(Point p, Orientation o) {
    if (o == Orientation::HalfTurn || o == Orientation::MirrorX) p.x_um = -p.x_um;
    if (o == Orientation::HalfTurn || o == Orientation::MirrorY) p.y_um = -p.y_um;
    return p;
}

struct Transform {
    Orientation orientation;
    Point shift;

    Point apply(Point p) const {
        const auto q = orient(p, orientation);
        return {q.x_um + shift.x_um, q.y_um + shift.y_um};
    }

    Box apply(Box b) const {
        const auto a = apply(b.low), z = apply(b.high);
        return {{std::min(a.x_um, z.x_um), std::min(a.y_um, z.y_um)},
                {std::max(a.x_um, z.x_um), std::max(a.y_um, z.y_um)}};
    }
};

// Check both directions. A socket can also carry a tab or a wall.
bool clears(const Geometry& a, const Geometry& b, Transform move) {
    for (const auto& wall : a.walls) {
        const auto w = move.apply(wall);
        if (overlaps(w, b.body)) return false;
        for (const auto& other : b.walls)
            if (overlaps(w, other)) return false;
        for (const auto& tab : b.tabs)
            if (overlaps(w, tab)) return false;
    }
    for (const auto& tab : a.tabs) {
        const auto t = move.apply(tab);
        if (!std::ranges::any_of(b.slots, [&](Box s) { return inside(t.low, s) && inside(t.high, s); })) return false;
        for (const auto& other : b.tabs)
            if (overlaps(t, other)) return false;
    }
    return true;
}

using Pair = std::pair<const Contact*, const Contact*>;

std::vector<Pair> engage(const Face& plug, const Face& socket, Transform move) {
    const auto& a = *plug.geometry;
    const auto& b = *socket.geometry;
    const auto [x, y] = orient(move.shift, move.orientation);
    if (!clears(a, b, move) || !clears(b, a, {move.orientation, {-x, -y}})) return {};

    // A pin can overhang an open edge. It cannot enter solid material between holes.
    std::vector<Pair> pairs;
    for (const auto& p : plug.contacts) {
        const Point q = move.apply(*p.centre);
        const auto s = std::ranges::find(socket.contacts, q, &Contact::centre);
        if (s != socket.contacts.end())
            pairs.emplace_back(&p, &*s);
        else if (inside(q, b.body))
            return {};
    }
    for (const auto& s : socket.contacts) {
        if (inside(*s.centre, move.apply(a.body)) &&
            std::ranges::none_of(pairs, [&](Pair pair) { return pair.second == &s; }))
            return {};
    }
    return pairs;
}

std::string location(const Pose& pose) {
    constexpr const char* names[] = {"straight", "180 deg", "mirror X", "mirror Y"};
    return pose.socket + " " + names[static_cast<int>(pose.orientation)] + " (" + to_string(pose.shift.x_um) + "," +
           to_string(pose.shift.y_um) + ") um";
}

bool known_role(Role r) { return r > Role::Unknown && r <= Role::CanL; }

std::string role(Role r) {
    if (!known_role(r)) return "unknown";
    constexpr const char* names[] = {"unknown", "ground", "supply", "TX", "RX", "D+", "D-", "CANH", "CANL"};
    return names[static_cast<int>(r)];
}

Role peer(Role r) {
    if (r == Role::Tx) return Role::Rx;
    if (r == Role::Rx) return Role::Tx;
    return r;
}

bool contains(const auto& list, const auto& value) { return std::ranges::find(list, value) != list.end(); }

// Every pose with electrical contact aligns at least one pair of centres.
std::set<std::pair<int, int>> offsets(const Face& plug, const Face& socket, Orientation o) {
    std::set<std::pair<int, int>> shifts;
    for (const auto& p : plug.contacts) {
        const auto a = orient(*p.centre, o);
        for (const auto& s : socket.contacts) {
            const int dx = s.centre->x_um - a.x_um, dy = s.centre->y_um - a.y_um;
            if (dx % *plug.pitch_um == 0 && dy % *plug.pitch_um == 0) shifts.emplace(dx, dy);
        }
    }
    return shifts;
}

}  // namespace

MatingAudit audit_mating(const Face& plug, const std::vector<Face>& sockets, const std::string& intended,
                         const std::vector<Orientation>& correct) {
    MatingAudit out;
    auto& checks = out.checks;
    if (!complete(plug) || blank(intended) || correct.empty() || !std::ranges::all_of(correct, valid_orientation)) {
        checks.push_back(missing(pins(plug) + " needs plug geometry and an intended pose."));
        return out;
    }
    std::set<std::string> refs{plug.ref};
    for (const auto& socket : sockets) {
        if (!refs.insert(socket.ref).second) {
            checks.push_back(missing(pins(socket) + " has an ambiguous reference."));
            return out;
        }
    }
    std::set<Orientation> seated;
    for (const auto& socket : sockets) {
        if (!complete(socket)) {
            checks.push_back(missing(pins(socket) + " needs complete socket geometry."));
            continue;
        }
        if (socket.interface_id != plug.interface_id || socket.pitch_um != plug.pitch_um) continue;
        const auto& a = *plug.geometry;
        const auto& b = *socket.geometry;
        const bool shrouded = plug.family != Family::PinHeader || socket.family != Family::PinHeader;
        const bool polarized = plug.family == Family::ShroudedKeyed || socket.family == Family::ShroudedKeyed;
        if ((shrouded && a.walls.empty() && b.walls.empty()) || (polarized && a.tabs.empty() && b.tabs.empty())) {
            checks.push_back(missing(pins(plug) + " and " + pins(socket) + " need the wall and key geometry."));
            continue;
        }
        for (const auto o :
             {Orientation::Straight, Orientation::HalfTurn, Orientation::MirrorX, Orientation::MirrorY}) {
            if (!contains(a.possible, o) || !contains(b.possible, o)) continue;
            for (const auto& [x, y] : offsets(plug, socket, o)) {
                const auto pairs = engage(plug, socket, {o, {x, y}});
                if (pairs.empty()) continue;
                Pose pose{socket.ref, o, {x, y}, {}};
                const bool expected = socket.ref == intended && !x && !y && contains(correct, o);
                std::string path = location(pose);
                for (const auto& [p, s] : pairs) {
                    pose.pairs.emplace_back(p->pin, s->pin);
                    const auto connection = plug.ref + "-" + p->pin + " " + role(p->role) + " -> " + socket.ref +
                                            "-" + s->pin + " " + role(s->role);
                    path += " [" + connection + "]";
                    if (!known_role(p->role) || !known_role(s->role))
                        checks.push_back(missing(location(pose) + " " + connection));
                    else if (expected)
                        checks.push_back(
                            result(peer(p->role) != s->role, kWiringCode, location(pose) + " " + connection));
                }
                if (!expected)
                    checks.push_back(result(true, kMateCode, path));
                else if (pairs.size() == plug.contacts.size() && pairs.size() == socket.contacts.size())
                    seated.insert(o);
                out.reachable.push_back(std::move(pose));
            }
        }
    }
    for (auto o : correct) {
        if (!seated.contains(o))
            checks.push_back(
                missing(pins(plug) + " cannot confirm full contact at " + location({intended, o, {}, {}})));
    }
    return out;
}

std::vector<Check> audit_order(const Face& plug, const std::vector<Travel>& travel, Tilt tilt) {
    const auto gap = [&] {
        return missing(pins(plug) +
                       " needs a keyed row, common tilt limits, a datum and contact travel with tolerances.");
    };
    if (!complete(plug) || !keyed(*plug.geometry) || !tilt.datum_x_um || !tilt.min_tan_ppm || !tilt.max_tan_ppm ||
        *tilt.min_tan_ppm > *tilt.max_tan_ppm || travel.size() != plug.contacts.size())
        return {gap()};

    std::vector<std::pair<const Contact*, const Travel*>> grounds, others;
    for (const auto& c : plug.contacts) {
        if (!known_role(c.role)) return {missing(plug.ref + "-" + c.pin + " has no contact role.")};
        const auto t = std::ranges::find(travel, c.pin, &Travel::pin);
        if (c.centre->y_um != plug.contacts.front().centre->y_um || t == travel.end() || !t->make_um ||
            !t->release_um || t->tolerance_um.value_or(-1) < 0)
            return {gap()};
        (c.role == Role::Ground ? grounds : others).emplace_back(&c, &*t);
    }
    if (grounds.empty() || others.empty()) return {gap()};

    std::vector<Check> checks;
    for (const auto& [g, gt] : grounds) {
        for (const auto& [p, pt] : others) {
            // The common datum cancels. The minimum of the linear difference is at one endpoint.
            const Wide dx = g->centre->x_um - p->centre->x_um;
            const int slope = dx < 0 ? *tilt.max_tan_ppm : *tilt.min_tan_ppm;
            for (const bool make : {true, false}) {
                const Wide low = Wide(make ? *gt->make_um : *gt->release_um) - *gt->tolerance_um;
                const Wide high = Wide(make ? *pt->make_um : *pt->release_um) + *pt->tolerance_um;
                const Wide margin = (low - high) * 1'000'000 + dx * slope;
                const char* order =
                    margin == 0 ? "simultaneous" : ((margin > 0) == make ? "ground first" : "ground last");
                checks.push_back(result(
                    margin <= 0, kOrderCode,
                    plug.ref + "-" + g->pin + " ground vs " + plug.ref + "-" + p->pin + " " + role(p->role) +
                        (make ? " insertion" : " withdrawal") + " (" + order + ") at datum x=" +
                        to_string(*tilt.datum_x_um) + " um. (" + to_string(low) + " - " + to_string(high) +
                        ") * 1000000 + (" + to_string(g->centre->x_um) + " - " + to_string(p->centre->x_um) + ") * " +
                        to_string(slope) + " = " + to_string(margin) + " pm. The margin must exceed zero."));
            }
        }
    }
    return checks;
}

Check audit_switch(const std::string& ref, const std::array<std::string, 4>& pins, const std::string& trace_a,
                   const std::string& trace_b) {
    const auto a = std::ranges::find(pins, trace_a), b = std::ranges::find(pins, trace_b);
    const auto path = ref + "-" + trace_a + " -> " + ref + "-" + trace_b;
    if (blank(ref) || a == pins.end() || b == pins.end() || std::ranges::any_of(pins, blank) ||
        std::set<std::string>(pins.begin(), pins.end()).size() != 4)
        return missing(path + " needs four distinct pins and both fixed pairs.");
    const bool shorted = (a - pins.begin()) / 2 == (b - pins.begin()) / 2;
    return result(shorted, kWiringCode,
                  path + (shorted ? " stays closed." : " crosses the switch.") + " Fixed pairs " + pins[0] + "-" +
                      pins[1] + " and " + pins[2] + "-" + pins[3] + ".");
}

namespace {

std::string terminal(Terminal t) {
    if (t < Terminal::Unknown || t > Terminal::Cathode) return "unknown";
    constexpr const char* names[] = {"unknown",   "gate",    "drain", "source", "base",
                                     "collector", "emitter", "anode", "cathode"};
    return names[static_cast<int>(t)];
}

}  // namespace

std::vector<Check> audit_device(const std::string& ref, Device device, const std::vector<Lead>& leads,
                                std::optional<int> forward_mv) {
    using T = Terminal;
    const bool bjt = device == Device::Npn || device == Device::Pnp;
    const bool diode = device == Device::Diode;
    std::set<T> expected{T::Gate, T::Drain, T::Source};
    if (bjt) expected = {T::Base, T::Collector, T::Emitter};
    if (diode) expected = {T::Anode, T::Cathode};
    std::set<T> physical;
    std::set<std::string> ids;
    std::string path = ref;
    bool inverted = false, known = true;
    for (const auto& lead : leads) {
        path += " [" + lead.pin + " " + terminal(lead.physical) + " -> " + terminal(lead.wired_as) + "]";
        physical.insert(lead.physical);
        ids.insert(lead.pin);
        if (blank(lead.pin) || !expected.contains(lead.wired_as)) known = false;
        if (lead.physical != lead.wired_as) inverted = true;
    }
    if (blank(ref) || device <= Device::Unknown || device > Device::Diode || !known || physical != expected ||
        leads.size() != expected.size() || ids.size() != leads.size())
        return {missing(path + " needs a device type and a complete pin map.")};

    std::vector<Check> checks{result(inverted, kWiringCode, path)};
    if (bjt) return checks;

    const bool n = device == Device::NMos;
    const auto a = std::ranges::find(leads, diode ? T::Anode : (n ? T::Source : T::Drain), &Lead::physical);
    const auto k = std::ranges::find(leads, diode ? T::Cathode : (n ? T::Drain : T::Source), &Lead::physical);
    const auto junction = ref + "-" + a->pin + (diode ? " diode -> " : " body diode -> ") + ref + "-" + k->pin;
    if (!a->off_mv || !k->off_mv || forward_mv.value_or(0) <= 0) {
        checks.push_back(missing(junction + " needs both off-state voltages and the forward voltage."));
    } else {
        const Wide drop = Wide(*a->off_mv) - *k->off_mv;
        checks.push_back(result(drop >= *forward_mv, kWiringCode,
                                junction + " at " + to_string(*a->off_mv) + " - " + to_string(*k->off_mv) + " = " +
                                    to_string(drop) + " mV. Forward threshold " + to_string(*forward_mv) + " mV."));
    }
    return checks;
}

Check audit_bias(const std::string& ref, const PartThermalElectricalRecord& part, double bias_v, double minimum_f) {
    const auto& curve = part.dc_bias_capacitance;
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s.precision(std::numeric_limits<double>::max_digits10);
    s << ref << " at " << bias_v << " V. Minimum " << minimum_f << " F. ";
    const auto value = part.capacitance_at_dc_bias_f(bias_v);
    if (blank(ref) || !std::isfinite(minimum_f) || minimum_f <= 0 || !value || !std::isfinite(*value) ||
        curve.unit != "F" || blank(curve.source) || curve.qualification == PartValueQualification::Unknown ||
        curve.qualification == PartValueQualification::InferredFallback ||
        std::abs(bias_v) < curve.points.front().dc_voltage_v || std::abs(bias_v) > curve.points.back().dc_voltage_v)
        return missing(s.str() + "Supply a positive limit and a cited curve that covers this voltage.");
    s << curve.source << " gives ";
    const auto hi = std::ranges::lower_bound(curve.points, std::abs(bias_v), {}, &PartDcBiasPoint::dc_voltage_v);
    if (hi->dc_voltage_v != std::abs(bias_v)) {
        const auto& lo = *(hi - 1);
        s << lo.capacitance_f << " + (" << std::abs(bias_v) << " - " << lo.dc_voltage_v << ") / (" << hi->dc_voltage_v
          << " - " << lo.dc_voltage_v << ") * (" << hi->capacitance_f << " - " << lo.capacitance_f << ") = ";
    }
    s << *value << " F.";
    return result(*value < minimum_f, kValueCode, s.str());
}

Check audit_crystal(const Crystal& load) {
    // At most 10^9 fF per term keeps both cross products inside 64 bits.
    const auto valid_ff = [](std::optional<int> value) { return value && *value >= 0 && *value <= 1'000'000'000; };
    if (blank(load.ref) || !valid_ff(load.c1) || !valid_ff(load.c2) || !valid_ff(load.stray) ||
        !valid_ff(load.target) || !valid_ff(load.tolerance) || !*load.c1 || !*load.c2 || !*load.target)
        return missing(load.ref + " needs C1, C2, stray capacitance, target and tolerance in fF.");
    const Wide a = *load.c1, b = *load.c2, d = a + b;
    const Wide numerator = a * b + *load.stray * d;
    const Wide error = numerator - *load.target * d;
    std::string s = load.ref + " CL = (" + to_string(a) + " * " + to_string(b) + ") / (" + to_string(a) + " + " +
                    to_string(b) + ") + " + to_string(*load.stray) + " = " + to_string(numerator) + "/" +
                    to_string(d) + " fF. Target " + to_string(*load.target) + " +/- " + to_string(*load.tolerance) +
                    " fF.";
    if (a != b || *load.stray != 0)
        s += " Do not use 2 * CL per capacitor. That rule requires equal capacitors and zero stray capacitance.";
    return result(std::abs(error) > *load.tolerance * d, kValueCode, s);
}

}  // namespace kr::pin_audit
