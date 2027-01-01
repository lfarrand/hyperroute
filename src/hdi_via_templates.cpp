// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hdi_via_templates.hpp"

#include "aperture_check.hpp"
#include "kr/copper_connected.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
using Kind = ViaStructureKind;
namespace json = rule_json;
using detail::plot_json_string;
constexpr std::array builds{"1+N+1", "2+N+2", "3+N+3", "any"};
constexpr std::array kinds{"stack", "stagger", "vippo", "pair"};

template<class T>
T choice(const auto& names, const std::string& name) {
    const auto it = std::ranges::find(names, name);
    if (it == names.end()) throw std::invalid_argument("Unknown HDI type.");
    return static_cast<T>(it - names.begin());
}

int number(const json::Value& value) {
    if (!value.is_int || value.int_val < -100000000 || value.int_val > 100000000)
        throw std::invalid_argument("Invalid HDI dimension.");
    return static_cast<int>(value.int_val);
}

int integer(const json::Value& object, const char* key) {
    return number(json::get(object, key, json::Kind::Number));
}

ViaOffset offset(const json::Value& object, const char* key) {
    const auto& a = json::get(object, key, json::Kind::Array).arr_val;
    if (a.size() != 2) throw std::invalid_argument("Supply two HDI coordinates.");
    return {number(a[0]), number(a[1])};
}

std::string point(ViaOffset p) {
    return "[" + std::to_string(p.x_nm) + "," + std::to_string(p.y_nm) + "]";
}

void validate(const HdiViaTemplates& lib) {
    if (lib.build < HdiBuild::OnePlusN || lib.build > HdiBuild::AnyLayer ||
        lib.presses < 1 || lib.presses > 5 || lib.max_stack < 1 || lib.max_stack > 11 ||
        lib.min_stagger_nm < 0 || lib.min_stagger_nm > 100000000 ||
        lib.width_nm <= 0 || lib.width_nm > 100000000 || lib.templates.empty())
        throw std::invalid_argument("Invalid HDI process limits.");
    for (const auto& [id, t] : lib.templates) {
        const bool pair = t.kind == Kind::DifferentialWithReturnVias;
        const bool step = t.step != ViaOffset{};
        auto valid = [](ViaOffset p) {
            return std::max(std::abs(double(p.x_nm)), std::abs(double(p.y_nm))) <= 100000000;
        };
        if (id.find_first_not_of(" \t\r\n") == id.npos || t.kind < Kind::StackedMicrovia ||
            t.kind > Kind::DifferentialWithReturnVias || t.diameter_nm > 100000000 ||
            t.drill_nm <= 0 || t.diameter_nm <= t.drill_nm || t.antipad_nm <= 0 || t.antipad_nm > 100000000 ||
            !valid(t.step) || !valid(t.mate) || !valid(t.first_return) ||
            (!pair && (step != (t.kind == Kind::StaggeredMicrovia) || t.mate != ViaOffset{} ||
                       t.first_return != ViaOffset{})) ||
            (pair && (lib.reference.empty() || t.mate == ViaOffset{} || t.first_return == ViaOffset{} ||
                      t.mate == t.first_return)))
            throw std::invalid_argument("Invalid HDI template.");
    }
}

bool board_vippo(const KiCadPcb& pcb) {
    bool allow = false;
    for (const auto& p : pcb.properties) {
        if (p.key != "HdiVIPPO") continue;
        if (allow || p.value != "allow") return false;
        allow = true;
    }
    return allow;
}

Vec2 up(Vec2 p) { return {p.x, -p.y}; }

// Both ends of each path must touch existing copper. A net name alone
// cannot connect a return via. Do not assume that a zone will fill.
bool contact(const KiCadPcb& pcb, const KiCadVia& via, const std::string& layer, bool pad_only) {
    const auto p = via.position_um;
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            if (pad.net_name == via.net_name && pad.on_layer(layer) && pad.pad_type == "smd" &&
                norm(pad.position_um - p) < kZeroGap) return true;
    if (pad_only) return false;
    for (const auto* fill : pcb.filled_polygons_on_layer(layer, via.net_name))
        if (!fill->is_island && point_in_polygon(p, fill->pts_um)) return true;
    for (const auto& s : pcb.segments)
        if (s.net_name == via.net_name && s.layer == layer &&
            dist_point_shape(p, Shape::capsule(s.start_um, s.end_um, s.width_um / 2)) < kZeroGap) return true;
    for (const auto& a : pcb.arcs)
        if (a.net_name == via.net_name && a.layer == layer && a.distance_um(p) <= a.width_um / 2) return true;
    for (const auto& v : pcb.vias)
        if (v.net_name == via.net_name && v.spans_layer(layer) && norm(v.position_um - p) < kZeroGap) return true;
    return false;
}

void verify_stamp(const KiCadPcb& pcb, const PnsLayout& layout, const HdiViaTemplates& lib,
                  const ViaStructure& structure, const LayerSwitch& q, const ViaStamp& stamp,
                  RouterOptions options) {
    auto b = layout.board;
    auto& rules = b.via_span_rules;
    const bool vippo = structure.kind == Kind::VIPPO;
    rules.max_stacked_microvias = rules.enabled() ? std::min(rules.max_stacked_microvias, lib.max_stack)
                                                 : lib.max_stack;
    rules.min_stagger_um = std::max(rules.min_stagger_um, lib.min_stagger_nm / 1000.0);
    auto& policy = rules.via_in_pad;
    if (!policy.active()) policy.allow_global = lib.ipc4761_vii && board_vippo(pcb);
    policy.cap_mode = ViaInPadCapMode::RequirePluggedOrCapped;
    policy.enforce = true;
    const double gap = structure.hops.front().antipad_nm / 1000.0;
    options.min_clearance_um = std::max(options.min_clearance_um, gap);
    for (const auto& plane : b.planes) {
        auto& area = b.keepouts.emplace_back();
        area.allowed_net = plane.net;
        area.layer = plane.layer;
        area.shape = Shape::polygon(plane.outline, plane.windows);
    }

    const auto& edits = stamp.edits;
    const auto after = read_kicad_pcb(pcb.write_with_edits(edits), UnknownBoardToken::Preserve);
    if (after.vias.size() != pcb.vias.size() + edits.add_vias.size() ||
        after.segments.size() != pcb.segments.size() + edits.add_segments.size())
        throw std::invalid_argument("Incomplete HDI structure.");
    RouteResult trial;
    trial.nets.resize(b.nets.size());
    for (const auto& a : layout.arcs) trial.nets.at(a.net).arcs.push_back(a.arc);
    std::set<int> changed;
    const auto hops = structure.hops.size();
    const auto& from = b.layers.at(q.from).name;
    const auto& to = b.layers.at(q.to).name;
    if (vippo && !contact(pcb, edits.add_vias.front(), from, true) &&
        !contact(pcb, edits.add_vias.back(), to, true))
        throw std::invalid_argument("Center the VIPPO structure on an SMD pad.");
    for (std::size_t i = 0; i < edits.add_vias.size(); ++i) {
        const auto& v = after.vias[pcb.vias.size() + i];
        const int net = b.net_index(v.net_name);
        if (net < 0 || v.net_name != edits.add_vias[i].net_name || v.via_type != "micro" ||
            v.protection.filled != ViaFeature::Yes || (vippo && v.protection.capped != ViaFeature::Yes))
            throw std::invalid_argument("Check the HDI net and via finish.");
        if ((i % hops == 0 && !contact(pcb, v, from, false)) ||
            (i % hops == hops - 1 && !contact(pcb, v, to, false)))
            throw std::invalid_argument("Connect both ends of each HDI path.");
        for (const auto& old : pcb.vias) {
            if (old.net_name != v.net_name || norm(old.position_um - v.position_um) >= kZeroGap ||
                (old.end_layer != v.start_layer && old.start_layer != v.end_layer)) continue;
            if (old.via_type != "micro" || pcb.effective_protection(old).filled != ViaFeature::Yes)
                throw std::invalid_argument("The existing via cannot support a stack.");
        }
        ViaPadstack spec;
        spec.kind = ViaKind::Micro;
        spec.diameter = v.size_um;
        spec.drill = v.drill_um;
        spec.layer_from = b.layer_index(v.start_layer);
        spec.layer_to = b.layer_index(v.end_layer);
        if (spec.layer_from < 0 || spec.layer_to != spec.layer_from + 1)
            throw std::invalid_argument("Invalid HDI layer order.");
        spec.plugged_or_capped = vippo;
        trial.nets.at(net).vias.push_back({static_cast<int>(b.vias.size()), up(v.position_um)});
        b.vias.push_back(spec);
        changed.insert(net);
    }
    for (std::size_t i = pcb.segments.size(); i < after.segments.size(); ++i) {
        const auto& s = after.segments[i];
        trial.nets.at(b.net_index(s.net_name)).wires.push_back(
            {b.layer_index(s.layer), s.width_um, {up(s.start_um), up(s.end_um)}});
    }
    auto failures = verify_routes(b, trial, options);
    // An area rule can reduce normal clearance. Keep the antipad floor.
    if (failures.empty() && options.dru_engine) {
        options.dru_engine = nullptr;
        failures = verify_routes(b, trial, options);
    }
    if (!failures.empty()) throw std::invalid_argument(failures.front().what);
    for (int net : changed)
        if (!copper_connected(b, trial, net, true)) throw std::invalid_argument("The HDI net is open.");
}
}  // namespace

std::string HdiViaTemplates::to_json() const {
    validate(*this);
    std::string out = R"({"schema_version":1,"build":)" + plot_json_string(builds.at(static_cast<int>(build))) +
        R"(,"presses":)" + std::to_string(presses) + R"(,"max_stack":)" + std::to_string(max_stack) +
        R"(,"min_stagger_nm":)" + std::to_string(min_stagger_nm) + R"(,"width_nm":)" + std::to_string(width_nm) +
        R"(,"ipc4761_vii":)" + (ipc4761_vii ? "true" : "false") + R"(,"reference":)" +
        plot_json_string(reference) + R"(,"templates":{)";
    for (const auto& [id, t] : templates) {
        if (out.back() != '{') out += ',';
        out += plot_json_string(id) + R"(:{"kind":)" + plot_json_string(kinds.at(static_cast<int>(t.kind))) +
            R"(,"diameter_nm":)" + std::to_string(t.diameter_nm) + R"(,"drill_nm":)" + std::to_string(t.drill_nm) +
            R"(,"antipad_nm":)" + std::to_string(t.antipad_nm) + R"(,"step_nm":)" + point(t.step) +
            R"(,"mate_nm":)" + point(t.mate) + R"(,"return_nm":)" + point(t.first_return) + "}";
    }
    return out + "}}";
}

HdiViaTemplates HdiViaTemplates::from_json(std::string_view text) {
    const auto root = json::parse(text, {"schema_version", "build", "presses", "max_stack", "min_stagger_nm",
                                         "width_nm", "ipc4761_vii", "reference", "templates"});
    HdiViaTemplates lib;
    lib.build = choice<HdiBuild>(builds, json::text(root, "build"));
    lib.presses = integer(root, "presses");
    lib.max_stack = integer(root, "max_stack");
    lib.min_stagger_nm = integer(root, "min_stagger_nm");
    lib.width_nm = integer(root, "width_nm");
    lib.ipc4761_vii = json::get(root, "ipc4761_vii", json::Kind::Bool).bool_val;
    lib.reference = json::get(root, "reference", json::Kind::String).str_val;
    for (const auto& [id, obj] : json::get(root, "templates", json::Kind::Object).obj_val) {
        json::fields(obj, {"kind", "diameter_nm", "drill_nm", "antipad_nm", "step_nm", "mate_nm", "return_nm"});
        lib.templates[id] = {choice<Kind>(kinds, json::text(obj, "kind")), integer(obj, "diameter_nm"),
                             integer(obj, "drill_nm"), integer(obj, "antipad_nm"), offset(obj, "step_nm"),
                             offset(obj, "mate_nm"), offset(obj, "return_nm")};
    }
    validate(lib);
    return lib;
}

HdiViaTemplates HdiViaTemplates::from_board(const KiCadPcb& pcb) {
    std::optional<HdiViaTemplates> lib;
    for (const auto& p : pcb.properties) {
        if (p.key != "HdiTemplates") continue;
        if (lib) throw std::invalid_argument("Use only one HdiTemplates property.");
        lib = from_json(p.value);
    }
    if (!lib) throw std::invalid_argument("Set the HdiTemplates board property.");
    return std::move(*lib);
}

std::vector<ViaStructure> HdiViaTemplates::resolve(int layers, const LayerSwitch& q) const {
    validate(*this);
    const int lo = std::min(q.from, q.to), hi = std::max(q.from, q.to);
    if ((layers != 8 && layers != 10 && layers != 12) || lo < 0 || hi >= layers || lo == hi)
        throw std::invalid_argument("Select two copper layers on an 8, 10 or 12 layer board.");
    const auto graph = HdiLaminationGraph::build(layers, build);
    if (graph.sequential_presses > presses) throw std::invalid_argument("Too many HDI press cycles.");
    for (int i = lo; i < hi; ++i)
        if (!graph.drill_step({i, i + 1}, "micro")) throw std::invalid_argument("No laser step for this layer pair.");

    auto square = [](std::int64_t x) { return x * x; };
    std::vector<ViaStructure> result;
    for (const auto& [id, t] : templates) {
        const bool pair = t.kind == Kind::DifferentialWithReturnVias;
        const bool vippo = t.kind == Kind::VIPPO;
        if ((q.kind && t.kind != *q.kind) || pair != !q.mate.empty() || (vippo && !ipc4761_vii) ||
            (pair && q.ground != reference) || (t.step == ViaOffset{} && hi - lo > max_stack) ||
            (hi - lo > 1 && t.step != ViaOffset{} &&
             square(t.step.x_nm) + square(t.step.y_nm) < square(min_stagger_nm)))
            continue;
        ViaStructure s{id, t.kind, {}, t.mate};
        if (pair) s.returns = {t.first_return, {t.mate.x_nm - t.first_return.x_nm,
                                               t.mate.y_nm - t.first_return.y_nm}};
        for (int i = lo; i < hi; ++i) {
            const ViaOffset pos{(i - lo) * t.step.x_nm, (i - lo) * t.step.y_nm};
            s.hops.push_back({i, i + 1, pos, t.diameter_nm, t.drill_nm, t.antipad_nm, true, vippo});
        }
        result.push_back(std::move(s));
    }
    return result;
}

ViaStamp HdiViaTemplates::preview(const KiCadPcb& pcb, const PnsLayout& layout, const KiCadBoardRules& rules,
                                   RouterOptions options, const LayerSwitch& q) const {
    const auto layers = pcb.copper_layer_names();
    const int n = static_cast<int>(layers.size());
    if (layers.size() != layout.board.layers.size() || !rules.allow_microvias.value_or(true))
        throw std::invalid_argument("Check the physical stack and the microvia permission.");
    options.hole_to_hole_um = std::max(options.hole_to_hole_um, rules.min_hole_to_hole_um.value_or(0));
    std::string error = "No legal HDI template for this layer pair.";
    for (const auto& s : resolve(n, q)) {
        const auto& hop = s.hops.front();
        if ((s.kind == Kind::VIPPO && (layout.board.forbid_via_in_pad || !board_vippo(pcb))) ||
            hop.diameter_nm / 1000.0 < rules.min_microvia_diameter_um.value_or(0) ||
            hop.drill_nm / 1000.0 < rules.min_microvia_drill_um.value_or(0) ||
            (hop.diameter_nm - hop.drill_nm) / 2000.0 < rules.min_via_annular_width_um.value_or(0))
            continue;
        HdiLayerSwitcher engine(n, build, presses, hop.antipad_nm, width_nm);
        auto stamp = engine.preview(q, {&s, 1});
        if (!stamp || (!stamp->edits.add_segments.empty() && width_nm / 1000.0 < rules.min_track_width_um.value_or(0)))
            continue;
        try {
            verify_stamp(pcb, layout, *this, s, q, *stamp, options);
            return std::move(*stamp);
        } catch (const std::invalid_argument& e) {
            error = e.what();
        }
    }
    throw std::invalid_argument(error);
}
}  // namespace kr
