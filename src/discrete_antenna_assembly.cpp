// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/discrete_antenna_assembly.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <utility>

#include "aperture_check.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

namespace kr {
namespace {

using Ant = DiscreteAntenna;
using Assembly = DiscreteAntennaAssembly;
using Nm = Ant::Nm;
using Point = Ant::Point;
using Volume = Ant::Volume;
using Role = Ant::Role;
using Finish = Ant::Spring::Finish;
using rule_json::Value;
using rule_json::Kind;
using rule_json::get;
using rule_json::fields;
using std::string;
using std::to_string;

constexpr std::array roles{"anchor", "feed", "return", "short", "tuning", "ground"};
constexpr std::array finishes{"unknown", "gold", "enig", "other"};
constexpr std::array sites{"unknown", "corner", "edge"};
constexpr std::array substrates{"unknown", "ABS", "PC", "glass"};
constexpr std::array forms{"whip", "left_helix", "right_helix"};
constexpr std::array states{"invalid", "unassessed", "assessed"};

string quote(std::string_view text) { return detail::plot_json_string(text); }

template<class T, class F>
string array_json(const std::vector<T>& data, F encode) {
    string out = "[";
    for (const auto& v : data) {
        if (out.size() > 1) out += ',';
        out += encode(v);
    }
    return out + "]";
}

template<class E, std::size_t N>
string label(E value, const std::array<const char*, N>& names) {
    return quote(names.at(static_cast<std::size_t>(value)));
}

string point(Point p) {
    return "[" + to_string(p.x) + "," + to_string(p.y) + "," + to_string(p.z) + "]";
}

string volume(Volume v) { return "[" + point(v.low) + "," + point(v.high) + "]"; }

string land_json(const Ant::Land& p) {
    string spring = "null";
    if (p.spring) {
        const auto& s = *p.spring;
        spring = "{\"min_compressed_nm\":" + to_string(s.min_compressed_nm) +
                 ",\"nominal_gap_nm\":" + to_string(s.nominal_gap_nm) +
                 ",\"max_working_nm\":" + to_string(s.max_working_nm) +
                 ",\"gap_tolerance_nm\":" + to_string(s.gap_tolerance_nm) +
                 ",\"finish\":" + label(s.finish, finishes) + "}";
    }
    return "{\"reference\":" + quote(p.reference) + ",\"number\":" + quote(p.number) +
           ",\"layer\":" + quote(p.layer) + ",\"net\":" + quote(p.net) + ",\"role\":" + label(p.role, roles) +
           ",\"drawing_nm\":" + point(p.drawing_nm) + ",\"installed_nm\":" + point(p.installed_nm) +
           ",\"spring\":" + spring + "}";
}

string cable_json(const Ant::Cable& c) {
    return "{\"variant\":" + quote(c.variant) + ",\"required_mate\":" + quote(c.required_mate) +
           ",\"installed_mate\":" + quote(c.installed_mate) + ",\"min_bend_nm\":" + to_string(c.min_bend_nm) +
           ",\"installed_bend_nm\":" + to_string(c.installed_bend_nm) +
           ",\"corridor_nm\":" + volume(c.corridor_nm) + "}";
}

string mounting_json(const Ant& a) {
    if (const auto* c = std::get_if<Ant::Chip>(&a.mounting))
        return "{\"family\":\"chip\",\"site\":" + label(c->site, sites) +
               ",\"reference_x_nm\":" + to_string(c->reference_x_nm) + ",\"reference_y_nm\":" + to_string(c->reference_y_nm) +
               ",\"ground_x_nm\":" + to_string(c->ground_x_nm) + ",\"ground_y_nm\":" + to_string(c->ground_y_nm) +
               ",\"keepout_nm\":" + volume(c->keepout_nm) + "}";
    if (std::holds_alternative<Ant::StampedPifa>(a.mounting)) return "{\"family\":\"stamped_pifa\"}";
    if (const auto* f = std::get_if<Ant::Flex>(&a.mounting))
        return "{\"family\":\"flex\",\"coax\":" + cable_json(f->coax) + ",\"surface\":" + quote(f->surface) +
               ",\"adhesive\":" + quote(f->adhesive) + ",\"substrate\":" + label(f->substrate, substrates) +
               ",\"peel_offset_nm\":" + to_string(f->peel_offset_nm) + "}";
    if (const auto* l = std::get_if<Ant::Lds>(&a.mounting))
        return "{\"family\":\"lds\",\"wall_interior_nm\":" + volume(l->wall_interior_nm) +
               ",\"clearance_nm\":" + to_string(l->clearance_nm) + "}";
    const auto& e = std::get<Ant::External>(a.mounting);
    return "{\"family\":\"external\",\"coax\":" + cable_json(e.coax) + ",\"form\":" + label(e.form, forms) + "}";
}

// Evidence is deliberately outside the identity of the installation it describes.
string installation_json(const Ant& a) {
    return "{\"part_variant\":" + quote(a.part_variant) + ",\"host_drawing\":" + quote(a.host_drawing) +
           ",\"board_sha256\":" + quote(a.board_sha256) + ",\"datasheet\":" + quote(a.datasheet) +
           ",\"return_net\":" + quote(a.return_net) + ",\"orientation\":" + quote(a.orientation) +
           ",\"position_tolerance_nm\":" + to_string(a.position_tolerance_nm) +
           ",\"body_nm\":" + volume(a.body_nm) + ",\"lands\":" + array_json(a.lands, land_json) +
           ",\"obstacles_nm\":" + array_json(a.obstacles_nm, volume) + ",\"mounting\":" + mounting_json(a) +
           ",\"solid_model\":" + quote(a.solid_model) + "}";
}

string evidence_json(const Ant::Evidence& e) {
    return "{\"source\":" + quote(e.source) + ",\"installation_sha256\":" + quote(e.installation_sha256) + "}";
}

const string& str(const Value& obj, const char* key) { return get(obj, key, Kind::String).str_val; }

Nm integer(const Value& v) {
    if (!v.is_int) throw std::invalid_argument("expected integer nm");
    return v.int_val;
}

Nm nm(const Value& obj, const char* key) { return integer(get(obj, key, Kind::Number)); }

template<class E, std::size_t N>
E choice(const Value& obj, const char* key, const std::array<const char*, N>& names) {
    const auto& name = str(obj, key);
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) throw std::invalid_argument("unknown antenna field value");
    return static_cast<E>(it - names.begin());
}

Point read_point(const Value& v) {
    const auto& p = v.arr_val;
    if (p.size() != 3) throw std::invalid_argument("expected xyz");
    return {integer(p[0]), integer(p[1]), integer(p[2])};
}

Volume read_volume(const Value& v) {
    if (v.arr_val.size() != 2) throw std::invalid_argument("expected two opposite corners");
    return {read_point(v.arr_val[0]), read_point(v.arr_val[1])};
}

Ant::Land read_land(const Value& v) {
    fields(v, {"reference", "number", "layer", "net", "role", "drawing_nm", "installed_nm", "spring"});
    Ant::Land p{str(v, "reference"), str(v, "number"), str(v, "layer"), str(v, "net"), choice<Role>(v, "role", roles),
                read_point(get(v, "drawing_nm", Kind::Array)), read_point(get(v, "installed_nm", Kind::Array)), {}};
    const auto it = v.obj_val.find("spring");
    if (it == v.obj_val.end()) throw std::invalid_argument("missing spring field");
    const auto& s = it->second;
    if (s.kind != Kind::Null) {
        fields(s, {"min_compressed_nm", "nominal_gap_nm", "max_working_nm", "gap_tolerance_nm", "finish"});
        p.spring = Ant::Spring{nm(s, "min_compressed_nm"), nm(s, "nominal_gap_nm"), nm(s, "max_working_nm"),
                               nm(s, "gap_tolerance_nm"), choice<Finish>(s, "finish", finishes)};
    }
    return p;
}

Ant::Cable read_cable(const Value& v) {
    fields(v, {"variant", "required_mate", "installed_mate", "min_bend_nm", "installed_bend_nm", "corridor_nm"});
    return {str(v, "variant"), str(v, "required_mate"), str(v, "installed_mate"), nm(v, "min_bend_nm"),
            nm(v, "installed_bend_nm"), read_volume(get(v, "corridor_nm", Kind::Array))};
}

decltype(Ant::mounting) read_mounting(const Value& m) {
    const auto& family = str(m, "family");
    if (family == "chip") {
        fields(m, {"family", "site", "reference_x_nm", "reference_y_nm", "ground_x_nm", "ground_y_nm", "keepout_nm"});
        return Ant::Chip{choice<Ant::Chip::Site>(m, "site", sites), nm(m, "reference_x_nm"), nm(m, "reference_y_nm"),
                         nm(m, "ground_x_nm"), nm(m, "ground_y_nm"), read_volume(get(m, "keepout_nm", Kind::Array))};
    }
    if (family == "stamped_pifa") {
        fields(m, {"family"});
        return Ant::StampedPifa{};
    }
    if (family == "flex") {
        fields(m, {"family", "coax", "surface", "adhesive", "substrate", "peel_offset_nm"});
        return Ant::Flex{read_cable(get(m, "coax", Kind::Object)), str(m, "surface"), str(m, "adhesive"),
                         choice<Ant::Flex::Substrate>(m, "substrate", substrates), nm(m, "peel_offset_nm")};
    }
    if (family == "lds") {
        fields(m, {"family", "wall_interior_nm", "clearance_nm"});
        return Ant::Lds{read_volume(get(m, "wall_interior_nm", Kind::Array)), nm(m, "clearance_nm")};
    }
    if (family == "external") {
        fields(m, {"family", "coax", "form"});
        return Ant::External{read_cable(get(m, "coax", Kind::Object)), choice<Ant::External::Form>(m, "form", forms)};
    }
    throw std::invalid_argument("unknown antenna mounting");
}

Ant::Evidence read_evidence(const Value& e) {
    fields(e, {"source", "installation_sha256"});
    return {str(e, "source"), str(e, "installation_sha256")};
}

}  // namespace

DiscreteAntenna DiscreteAntennaAssembler::from_json(std::string_view json) {
    const auto root = rule_json::parse(json, {"schema_version", "schema", "installation", "one_port",
                                             "embedded_pattern", "scene", "assessment"});
    if (str(root, "schema") != "kr.discrete_antenna") throw std::invalid_argument("wrong antenna schema");
    const auto& v = get(root, "installation", Kind::Object);
    fields(v, {"part_variant", "host_drawing", "board_sha256", "datasheet", "return_net", "orientation",
               "position_tolerance_nm", "body_nm", "lands", "obstacles_nm", "mounting", "solid_model"});
    Ant a;
    a.part_variant = str(v, "part_variant");
    a.host_drawing = str(v, "host_drawing");
    a.board_sha256 = str(v, "board_sha256");
    a.datasheet = str(v, "datasheet");
    a.return_net = str(v, "return_net");
    a.orientation = str(v, "orientation");
    a.position_tolerance_nm = nm(v, "position_tolerance_nm");
    a.body_nm = read_volume(get(v, "body_nm", Kind::Array));
    for (const auto& p : get(v, "lands", Kind::Array).arr_val) a.lands.push_back(read_land(p));
    for (const auto& b : get(v, "obstacles_nm", Kind::Array).arr_val) a.obstacles_nm.push_back(read_volume(b));
    a.mounting = read_mounting(get(v, "mounting", Kind::Object));
    a.solid_model = str(v, "solid_model");
    a.one_port = read_evidence(get(root, "one_port", Kind::Object));
    a.embedded_pattern = read_evidence(get(root, "embedded_pattern", Kind::Object));
    return a;
}

namespace {

// Within +/-4 m, the cutout's conversion to micrometres and back stays within
// its 1e-6 nm rounding tolerance. Check before any differences or sums.
constexpr Nm limit_nm = 4'000'000'000;
bool bounded(Nm n) { return n >= -limit_nm && n <= limit_nm; }
bool bounded(Point p) { return bounded(p.x) && bounded(p.y) && bounded(p.z); }
bool positive(Nm n) { return n > 0 && bounded(n); }
bool blank(const string& s) { return s.find_first_not_of(" \t\r\n") == string::npos; }

bool valid(Volume v) {
    return bounded(v.low) && bounded(v.high) && v.low.x < v.high.x && v.low.y < v.high.y && v.low.z < v.high.z;
}

bool contains(Volume v, Point p, Nm margin = 0) {
    return v.low.x + margin <= p.x && p.x <= v.high.x - margin &&
           v.low.y + margin <= p.y && p.y <= v.high.y - margin &&
           v.low.z + margin <= p.z && p.z <= v.high.z - margin;
}

bool intersects(Volume a, Volume b, bool include_touch) {
    auto overlap = [include_touch](Nm lo, Nm hi) { return include_touch ? lo <= hi : lo < hi; };
    return overlap(std::max(a.low.x, b.low.x), std::min(a.high.x, b.high.x)) &&
           overlap(std::max(a.low.y, b.low.y), std::min(a.high.y, b.high.y)) &&
           overlap(std::max(a.low.z, b.low.z), std::min(a.high.z, b.high.z));
}

Vec2 xy(Point p) { return {static_cast<double>(p.x) / 1000, static_cast<double>(p.y) / 1000}; }

Em3dTerminal terminal(const Ant::Land& p) {
    return {{p.reference, p.number}, p.layer, p.net, xy(p.installed_nm)};
}

struct InstallationCheck {
    const Ant& a;
    Assembly& out;
    const Ant::Land* feed = nullptr;
    const Ant::Land* reference = nullptr;
    Box region{};

    void reserve(Volume v, const string& name) {
        if (!valid(v)) {
            out.errors.push_back(name + ".invalid_volume");
            return;
        }
        out.boxes.push_back({name, v});
        region.add(xy(v.low));
        region.add(xy(v.high));
        for (const auto& obstacle : a.obstacles_nm) {
            if (intersects(v, obstacle, false)) {
                out.errors.push_back(name + ".collision");
                break;
            }
        }
    }

    void spring(const Ant::Land& p, const string& id) {
        if (!p.spring) {
            out.errors.push_back(id + ".missing_spring");
            return;
        }
        const auto& s = *p.spring;
        if (s.finish != Finish::Gold && s.finish != Finish::Enig) out.errors.push_back(id + ".finish");
        if (!positive(s.min_compressed_nm) || !positive(s.max_working_nm) ||
            s.max_working_nm <= s.min_compressed_nm || !positive(s.nominal_gap_nm) ||
            s.gap_tolerance_nm < 0 || !bounded(s.gap_tolerance_nm) ||
            s.nominal_gap_nm - s.gap_tolerance_nm < s.min_compressed_nm ||
            s.nominal_gap_nm + s.gap_tolerance_nm > s.max_working_nm) {
            out.errors.push_back(id + ".travel");
            return;
        }
        auto top = p.installed_nm;
        top.z += s.nominal_gap_nm;
        if (!contains(a.body_nm, top)) out.errors.push_back(id + ".off_body");
    }

    void contacts() {
        const bool pifa = std::holds_alternative<Ant::StampedPifa>(a.mounting);
        const bool sprung = pifa || std::holds_alternative<Ant::Lds>(a.mounting);
        std::set<std::pair<string, string>> ids;
        for (const auto& p : a.lands) {
            const string id = p.reference + "." + p.number;
            if (blank(p.reference) || blank(p.number) || blank(p.layer) || !ids.emplace(p.reference, p.number).second)
                out.errors.push_back(id + ".pad");
            if (!bounded(p.installed_nm) || !bounded(p.drawing_nm)) {
                out.errors.push_back(id + ".position");
                continue;
            }
            const auto q = p.installed_nm;
            const auto d = p.drawing_nm;
            region.add(xy(q));
            auto off = [&](Nm delta) { return delta > a.position_tolerance_nm || -delta > a.position_tolerance_nm; };
            if (off(q.x - d.x) || off(q.y - d.y) || off(q.z - d.z)) out.errors.push_back(id + ".alignment");
            if (p.role == Role::Anchor ? !p.net.empty() : blank(p.net)) out.errors.push_back(id + ".net");
            if (p.role == Role::Feed) {
                if (feed || p.net == a.return_net) out.errors.push_back(id + ".feed");
                feed = &p;
            }
            if (p.role == Role::Return || p.role == Role::Short) {
                if (reference || pifa != (p.role == Role::Short)) out.errors.push_back(id + ".return_role");
                reference = &p;
            }
            if ((p.role == Role::Return || p.role == Role::Short || p.role == Role::Ground) && p.net != a.return_net)
                out.errors.push_back(id + ".return_net");
            if (p.spring || (sprung && p.role != Role::Anchor)) spring(p, id);
        }
        if (!feed) out.errors.push_back("missing_feed");
        if (!reference || blank(a.return_net)) out.errors.push_back("missing_return");
        if (feed && reference && feed->layer == reference->layer &&
            feed->installed_nm.x == reference->installed_nm.x && feed->installed_nm.y == reference->installed_nm.y)
            out.errors.push_back("coincident_terminals");
    }

    void cable(const Ant::Cable& c) {
        if (blank(c.variant) || blank(c.required_mate) || c.required_mate != c.installed_mate)
            out.errors.push_back("cable.mate");
        if (!positive(c.min_bend_nm) || !positive(c.installed_bend_nm) || c.installed_bend_nm < c.min_bend_nm)
            out.errors.push_back("cable.bend");
        reserve(c.corridor_nm, "corridor");
        if (!feed || !contains(c.corridor_nm, feed->installed_nm) || !intersects(a.body_nm, c.corridor_nm, true))
            out.errors.push_back("cable.disconnected");
    }

    void geometry() {
        if (blank(a.part_variant) || blank(a.host_drawing) || blank(a.orientation) ||
            a.board_sha256.size() != 64 || a.board_sha256.find_first_not_of("0123456789abcdef") != string::npos)
            out.errors.push_back("installation.identity");
        if (a.position_tolerance_nm < 0 || !bounded(a.position_tolerance_nm)) out.errors.push_back("tolerance");
        for (const auto& b : a.obstacles_nm)
            if (!valid(b)) out.errors.push_back("obstacle.invalid_volume");
        reserve(a.body_nm, std::holds_alternative<Ant::Lds>(a.mounting) ? "carrier" : "body");
        contacts();
        if (const auto* c = std::get_if<Ant::Chip>(&a.mounting)) {
            reserve(c->keepout_nm, "keepout");
            if (c->site == Ant::Chip::Site::Unknown) out.errors.push_back("chip.site");
            if (!positive(c->reference_x_nm) || !positive(c->reference_y_nm) ||
                !positive(c->ground_x_nm) || !positive(c->ground_y_nm))
                out.errors.push_back("chip.ground");
            else if (c->ground_x_nm < c->reference_x_nm || c->ground_y_nm < c->reference_y_nm)
                out.warnings.push_back("chip.undersized_ground_detuning");
        } else if (const auto* f = std::get_if<Ant::Flex>(&a.mounting)) {
            cable(f->coax);
            if (blank(f->surface) || blank(f->adhesive) || f->substrate == Ant::Flex::Substrate::Unknown ||
                f->peel_offset_nm < 0 || !bounded(f->peel_offset_nm)) out.errors.push_back("flex.mount");
            out.warnings.push_back("flex.dielectric_loading");
        } else if (const auto* l = std::get_if<Ant::Lds>(&a.mounting)) {
            out.boxes.push_back({"wall_interior", l->wall_interior_nm});
            if (!valid(l->wall_interior_nm) || !positive(l->clearance_nm) ||
                !contains(l->wall_interior_nm, a.body_nm.low, l->clearance_nm) ||
                !contains(l->wall_interior_nm, a.body_nm.high, l->clearance_nm))
                out.errors.push_back("lds.wall_clearance");
        } else if (const auto* e = std::get_if<Ant::External>(&a.mounting)) {
            cable(e->coax);
        }
        if (out.errors.empty()) {
            auto& cutout = out.cutout.emplace();
            cutout.box_um = region;
            cutout.ports.push_back({"feed", terminal(*feed), terminal(*reference)});
        } else {
            out.boxes.clear();
        }
    }

    // Index the original lands so the scene retains the exact XYZ coordinates,
    // including Z and any spring, without a second conversion through the cutout.
    string scene_json() const {
        if (!out.cutout) return "null";
        const auto boxes = array_json(out.boxes, [](const Assembly::SceneBox& box) {
            return "{\"purpose\":" + quote(box.purpose) + ",\"bounds_nm\":" + volume(box.bounds_nm) + "}";
        });
        return "{\"boxes\":" + boxes + ",\"ports\":[{\"name\":\"feed\",\"signal_land\":" +
               to_string(feed - a.lands.data()) + ",\"return_land\":" + to_string(reference - a.lands.data()) + "}]}";
    }
};

string assessment_json(const Assembly& out) {
    return "{\"installation_sha256\":" + quote(out.installation_sha256) + ",\"status\":" + label(out.status, states) +
           ",\"errors\":" + array_json(out.errors, quote) + ",\"missing\":" + array_json(out.missing, quote) +
           ",\"warnings\":" + array_json(out.warnings, quote) +
           ",\"matching_available\":" + (out.matching_available ? "true" : "false") +
           ",\"pattern_available\":" + (out.pattern_available ? "true" : "false") + "}";
}

}  // namespace

DiscreteAntennaAssembly DiscreteAntennaAssembler::assemble(const DiscreteAntenna& a) {
    Assembly out;
    const string installation = installation_json(a);
    out.installation_sha256 = input_sha256(installation);
    InstallationCheck check{a, out};
    check.geometry();
    if (blank(a.datasheet)) out.missing.push_back("datasheet");
    auto current = [&](const Ant::Evidence& e, const string& name) {
        if (blank(e.source)) return false;
        if (e.installation_sha256 != out.installation_sha256) {
            out.missing.push_back(name + ".host_mismatch");
            return false;
        }
        return out.errors.empty();
    };
    if (blank(a.one_port.source)) out.missing.push_back("one_port");
    out.matching_available = current(a.one_port, "one_port");
    out.pattern_available = current(a.embedded_pattern, "embedded_pattern");
    if (!out.errors.empty()) out.status = Assembly::Status::Invalid;
    else if (out.missing.empty()) out.status = Assembly::Status::Assessed;
    out.json = "{\"schema_version\":1,\"schema\":\"kr.discrete_antenna\",\"installation\":" + installation +
               ",\"one_port\":" + evidence_json(a.one_port) + ",\"embedded_pattern\":" + evidence_json(a.embedded_pattern) +
               ",\"scene\":" + check.scene_json() + ",\"assessment\":" + assessment_json(out) + "}";
    return out;
}

}  // namespace kr
