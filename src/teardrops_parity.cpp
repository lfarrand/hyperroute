// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/teardrops_parity.hpp"
#include "kr/input_sha256.hpp"
#include "kr/length_match.hpp"
#include "board_shapes.hpp"
#include "strict_json.hpp"

#include <future>
#include <iomanip>
#include <iterator>
#include <limits>
#include <type_traits>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using Options = TeardropParityOptions;
using Target = TeardropTarget;
using Reason = TeardropParitySkipReason;
using Style = TeardropStyle;
using Node = KiCadSExpr;
using Json = detail::JsonValue;
using Points = std::vector<Vec2>;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid teardrop data");
}

template <class Stream, class T> void field(Stream& io, T& value) {
    if constexpr (std::is_base_of_v<std::ostream, Stream>)
        io << ' ' << value;
    else
        require(bool(io >> value));
}

template <class Stream> void ring(Stream& io, Points& points) {
    auto count = points.size();
    field(io, count);
    require(count <= 1000000);
    points.resize(count);
    for (auto& p : points) {
        field(io, p.x);
        field(io, p.y);
    }
}

// Keep all reader fields, including source indices, keepout flags and region holes.
template <class Stream> void exchange(Stream& io, AltiumTeardropRecord& r) {
    int kind = int(r.primitive.index()), target = int(r.target), sizing = int(r.sizing);
    field(io, kind);
    field(io, target);
    field(io, sizing);
    require(kind >= 0 && kind <= 2 && target >= 0 && target <= 3 && sizing >= 0 && sizing <= 2);
    if constexpr (std::is_base_of_v<std::istream, Stream>) {
        if (kind == 1) r.primitive = AltiumArc{};
        if (kind == 2) r.primitive = AltiumTrack{};
        r.style = Style(kind);
        r.target = Target(target);
        r.sizing = TeardropSizingMode(sizing);
    }
    auto str = [&](std::string& s) {
        auto q = std::quoted(s);
        field(io, q);
    };
    str(r.junction_id);
    require(!r.junction_id.empty() && kind == int(r.style));
    field(io, r.length_percent);
    field(io, r.width_percent);
    str(r.opaque);
    std::visit(
        [&](auto& p) {
            using T = std::decay_t<decltype(p)>;
            field(io, p.index);
            field(io, p.net_index);
            str(p.layer);
            str(p.net);
            str(p.unique_id);
            field(io, p.locked);
            if constexpr (std::is_same_v<T, AltiumRegion>) {
                require(p.kind == AltiumRegionKind::Copper);
                if constexpr (std::is_base_of_v<std::istream, Stream>) p.is_teardrop = true;
                field(io, p.polygon_index);
                field(io, p.is_split_plane);
                str(p.keepout_restrictions);
                ring(io, p.outline_um);
                auto count = p.voids_um.size();
                field(io, count);
                require(count <= 100000);
                p.voids_um.resize(count);
                for (auto& hole : p.voids_um)
                    ring(io, hole);
            } else {
                field(io, p.width_um);
                field(io, p.keepout);
                if constexpr (std::is_same_v<T, AltiumArc>) {
                    field(io, p.center_um.x);
                    field(io, p.center_um.y);
                    field(io, p.radius_um);
                    field(io, p.start_angle_deg);
                    field(io, p.end_angle_deg);
                } else {
                    field(io, p.start_um.x);
                    field(io, p.start_um.y);
                    field(io, p.end_um.x);
                    field(io, p.end_um.y);
                }
            }
        },
        r.primitive);
}
} // namespace

bool AltiumTeardropRecord::locked() const {
    return std::visit([](const auto& p) { return p.locked; }, primitive);
}

std::string serialize_teardrop_record(const AltiumTeardropRecord& record) {
    auto copy = record;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "TD1" << std::setprecision(std::numeric_limits<double>::max_digits10);
    exchange(out, copy);
    return out.str();
}

AltiumTeardropRecord deserialize_teardrop_record(std::string_view data) {
    require(data.starts_with("TD1 "));
    std::istringstream in{std::string(data.substr(4))};
    in.imbue(std::locale::classic());
    AltiumTeardropRecord r;
    exchange(in, r);
    require((in >> std::ws).eof());
    return r;
}

bool has_teardrop(const std::vector<AltiumTeardropRecord>& records, std::string_view id) {
    return std::any_of(records.begin(), records.end(), [&](const auto& r) { return r.junction_id == id; });
}

namespace {
const std::map<std::string, double Options::*> numbers = {
    {"best_length_ratio", &Options::best_length_ratio},
    {"max_length_mm", &Options::max_length_mm},
    {"best_width_ratio", &Options::best_width_ratio},
    {"max_width_mm", &Options::max_width_mm},
    {"filter_ratio", &Options::filter_ratio},
    {"length_percent", &Options::length_percent},
    {"width_percent", &Options::width_percent},
    {"length_mm", &Options::length_mm},
    {"width_mm", &Options::width_mm},
    {"min_length_mm", &Options::min_length_mm},
    {"min_width_mm", &Options::min_width_mm},
    {"width_change_min_ratio", &Options::width_change_min_ratio},
    {"min_clearance_um", &Options::min_clearance_um},
    {"min_edge_clearance_um", &Options::min_edge_clearance_um},
    {"min_hole_clearance_um", &Options::min_hole_clearance_um},
    {"clearance_margin_um", &Options::clearance_margin_um},
};
const std::map<std::string, bool Options::*> switches = {
    {"curved_edges", &Options::curved_edges},
    {"allow_two_segments", &Options::allow_two_segments},
    {"prefer_zone_connections", &Options::prefer_zone_connections},
    {"only_when_needed", &Options::only_when_needed},
    {"td_onpadinzone", &Options::td_onpadinzone},
    {"board_setup", &Options::board_setup},
    {"adjust_to_fit", &Options::adjust_to_fit},
    {"allow_asymmetric_fit", &Options::allow_asymmetric_fit},
    {"force_teardrops", &Options::force_teardrops},
    {"enable_vias", &Options::enable_vias},
    {"enable_through_vias", &Options::enable_through_vias},
    {"enable_blind_buried_vias", &Options::enable_blind_buried_vias},
    {"enable_microvias", &Options::enable_microvias},
    {"enable_pads", &Options::enable_pads},
    {"enable_pth_pads", &Options::enable_pth_pads},
    {"enable_smd_pads", &Options::enable_smd_pads},
    {"enable_round_oval_pads", &Options::enable_round_oval_pads},
    {"enable_rect_custom_pads", &Options::enable_rect_custom_pads},
    {"enable_npth_testpoints", &Options::enable_npth_testpoints},
    {"enable_t_junctions", &Options::enable_t_junctions},
    {"enable_width_changes", &Options::enable_width_changes},
    {"skip_protected_high_speed", &Options::skip_protected_high_speed},
    {"allow_on_high_speed", &Options::allow_on_high_speed},
};
const std::map<std::string, std::set<std::string> Options::*> sets = {
    {"allowed_layers", &Options::allowed_layers},
    {"net_allowlist", &Options::net_allowlist},
    {"net_denylist", &Options::net_denylist},
    {"net_class_allowlist", &Options::net_class_allowlist},
    {"footprint_allowlist", &Options::footprint_allowlist},
    {"selected_uuids", &Options::selected_uuids},
    {"differential_nets", &Options::differential_nets},
    {"length_matched_nets", &Options::length_matched_nets},
    {"delay_matched_nets", &Options::delay_matched_nets},
    {"impedance_classes", &Options::impedance_classes},
};
} // namespace

const std::vector<TeardropOptionSpec>& teardrop_parity_option_specs() {
    static const auto specs = [] {
        std::vector<TeardropOptionSpec> result;
        auto add = [&](std::string key, std::string type) {
            auto flag = key, label = key;
            std::replace(flag.begin(), flag.end(), '_', '-');
            std::replace(label.begin(), label.end(), '_', ' ');
            label.front() -= 'a' - 'A';
            result.push_back({key, "--teardrop-" + flag, label, type});
        };
        add("operation", "add|update|remove");
        add("style", "zone|arc|track");
        add("sizing", "ratio_clamped|percentage_of_diameter|absolute_dimension");
        add("layer_scope", "all_copper|outer_only|inner_only|explicit");
        for (const auto& field : numbers) add(field.first, "number");
        for (const auto& field : switches) add(field.first, "boolean");
        for (const auto& field : sets) add(field.first, "string_list");
        add("region_bbox_um", "box");
        add("curved_edge_steps", "integer");
        return result;
    }();
    return specs;
}

namespace {
Vec2 normal(Vec2 p) {
    return {-p.y, p.x};
}
Vec2 unit(Vec2 p) {
    return p * (1 / norm(p));
}
Vec2 snap(Vec2 p) {
    return {std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000};
}

std::string scalar(const Node& n, std::string_view key) {
    auto* f = n.find(key);
    return f && f->size() > 1 ? f->atom_at(1) : "";
}
bool locked(const Node& n) {
    return (n.find("locked") && scalar(n, "locked") != "no") ||
           std::any_of(n.items.begin(), n.items.end(), [](const Node& item) {
               return !item.is_list && !item.quoted && item.atom == "locked";
           });
}
bool native_drop(const Node& n) {
    auto* attr = n.find("attr");
    return attr && attr->find("teardrop");
}

void validate(const Options& o) {
    for (double x : {o.best_length_ratio, o.max_length_mm, o.best_width_ratio, o.max_width_mm, o.filter_ratio,
                     o.length_percent, o.width_percent, o.length_mm, o.width_mm, o.min_length_mm, o.min_width_mm,
                     o.min_clearance_um, o.min_edge_clearance_um, o.min_hole_clearance_um, o.clearance_margin_um})
        require(x >= 0 && x <= 1e6);
    require(o.width_change_min_ratio >= 1 && std::isfinite(o.width_change_min_ratio) && o.curved_edge_steps >= 1 &&
            o.curved_edge_steps <= 1024);
}

void inherit(Options& o, const Json& setup, std::string_view shape, bool& enabled) {
    if (auto it = setup.obj_val.find("teardrop_options"); it != setup.obj_val.end()) {
        for (const auto& row : it->second.arr_val) {
            auto on = [&](const char* key, bool fallback) {
                if (!row.obj_val.contains(key)) return fallback;
                const auto& field = row.obj_val.at(key);
                require(field.kind == Json::Kind::Bool);
                return field.bool_val;
            };
            o.enable_vias &= on("td_onvia", true);
            o.enable_pth_pads &= on("td_onpthpad", true);
            o.enable_smd_pads &= on("td_onsmdpad", true);
            o.enable_rect_custom_pads &= !on("td_onroundshapesonly", false);
            o.enable_t_junctions &= on("td_ontrackend", true);
            o.enable_width_changes &= on("td_ontrackend", true);
        }
    }
    auto parameters = setup.obj_val.find("teardrop_parameters");
    if (parameters == setup.obj_val.end()) return;
    for (const auto& item : parameters->second.arr_val) {
        const auto& fields = item.obj_val;
        if (!fields.contains("td_target_name") || fields.at("td_target_name").str_val != shape) continue;
        auto number = [&](const char* key, double& v) {
            if (fields.contains(key)) {
                require(fields.at(key).kind == Json::Kind::Number);
                v = fields.at(key).num_val;
            }
        };
        auto flag = [&](const char* key, bool& v) {
            if (fields.contains(key)) {
                require(fields.at(key).kind == Json::Kind::Bool);
                v = fields.at(key).bool_val;
            }
        };
        number("td_length_ratio", o.best_length_ratio);
        number("td_height_ratio", o.best_width_ratio);
        number("td_maxlen", o.max_length_mm);
        number("td_maxheight", o.max_width_mm);
        number("td_width_to_size_filter_ratio", o.filter_ratio);
        flag("td_enabled", enabled);
        flag("td_only_when_needed", o.only_when_needed);
        flag("td_allow_use_two_tracks", o.allow_two_segments);
        flag("td_on_pad_in_zone", o.td_onpadinzone);
        flag("td_onpadinzone", o.td_onpadinzone);
        flag("td_prefer_zone_connections", o.prefer_zone_connections);
        double count = o.curved_edges ? o.curved_edge_steps : 0;
        number("td_curve_segcount", count);
        require(count >= 0 && count <= 1024);
        o.curved_edges = count > 0;
        if (o.curved_edges) o.curved_edge_steps = int(count);
        flag("td_curved_edges", o.curved_edges);
    }
}

bool local_options(Options& o, const Node& node, bool enabled) {
    const auto* td = node.find("teardrops");
    if (!td) return enabled;
    auto number = [&](const char* key, double& x) {
        if (auto* f = td->find(key)) x = f->number_at(1);
    };
    auto flag = [&](const char* key, bool& x) {
        if (td->find(key)) {
            auto value = scalar(*td, key);
            require(value == "yes" || value == "no");
            x = value == "yes";
        }
    };
    number("best_length_ratio", o.best_length_ratio);
    number("max_length", o.max_length_mm);
    number("best_width_ratio", o.best_width_ratio);
    number("max_width", o.max_width_mm);
    number("filter_ratio", o.filter_ratio);
    flag("curved_edges", o.curved_edges);
    flag("allow_two_segments", o.allow_two_segments);
    flag("prefer_zone_connections", o.prefer_zone_connections);
    flag("only_when_needed", o.only_when_needed);
    flag("td_onpadinzone", o.td_onpadinzone);
    flag("enabled", enabled);
    return enabled;
}

using Copper = std::variant<Shape, KiCadArc>;

double gap(const Copper& a, const Copper& b) {
    const auto* x = std::get_if<KiCadArc>(&a);
    const auto* y = std::get_if<KiCadArc>(&b);
    if (x && y) return x->arc_distance_um(*y) - (x->width_um + y->width_um) / 2;
    if (x) return x->distance_to_shape_um(std::get<Shape>(b)) - x->width_um / 2;
    if (y) return gap(b, a);
    return dist_shape_shape(std::get<Shape>(a), std::get<Shape>(b));
}

struct Obstacle {
    Copper shape;
    Reason reason;
    std::string net, layer;
    double floor = 0;
};

struct Scene {
    std::vector<Obstacle> objects;
    std::vector<detail::EdgeSegment> outline;
    std::set<std::string> unsupported;
    std::map<std::string, double> clearance;
    std::set<std::string> protected_nets;
    double hole, edge, base;

    void drawings(const Node& parent, const KiCadFootprint* fp) {
        for (const auto& item : parent.items) {
            auto layer = scalar(item, "layer");
            if (fp && item.head() == "zone" && item.find("keepout")) {
                auto rings = read_zone_rings(item);
                auto area = Shape::polygon(rings.outline_um, rings.cutouts_um);
                const auto* layers = item.find("layers");
                if (layers) {
                    for (size_t i = 1; i < layers->size(); ++i)
                        objects.push_back({area, Reason::ClearanceKeepout, "", layers->atom_at(i)});
                } else
                    objects.push_back({area, Reason::ClearanceKeepout, "", layer});
            }
            if (!layer.ends_with(".Cu") || !(item.head().starts_with("gr_") || item.head().starts_with("fp_")))
                continue;
            std::vector<Shape> shapes;
            if (!detail::copper_graphic_shapes(item, fp, shapes)) unsupported.insert(layer);
            for (auto& s : shapes)
                objects.push_back({std::move(s), Reason::ClearanceGraphicCopper, "", layer});
        }
    }

    Scene(const KiCadPcb& pcb, const Options& o, const KiCadDesignRules& rules)
        : hole(std::max(o.min_hole_clearance_um, rules.board_rules.min_hole_clearance_um.value_or(0))),
          edge(std::max(o.min_edge_clearance_um, rules.board_rules.min_copper_edge_clearance_um.value_or(0))),
          base(std::max(o.min_clearance_um, rules.board_rules.min_clearance_um.value_or(0))) {
        protected_nets = o.differential_nets;
        protected_nets.insert(o.length_matched_nets.begin(), o.length_matched_nets.end());
        protected_nets.insert(o.delay_matched_nets.begin(), o.delay_matched_nets.end());
        std::vector<std::string> warnings;
        for (const auto& match : read_protected_nets_from_pcb(pcb, &warnings))
            protected_nets.insert(match.nets.begin(), match.nets.end());
        for (const auto& pair : read_pair_intents_from_pcb(pcb, &warnings)) {
            protected_nets.insert(pair.net_p);
            protected_nets.insert(pair.net_n);
        }
        if (!warnings.empty()) throw std::invalid_argument(warnings.front());
        for (const auto& pair : discover_diff_pairs_by_name(pcb)) {
            protected_nets.insert(pair.net_p);
            protected_nets.insert(pair.net_n);
        }
        for (const auto& layer : rules.layer_constraints)
            base = std::max(base, layer.min_clearance_um.value_or(0));
        for (const auto& n : pcb.nets) {
            for (auto name : rules.net_classes_for_net(n.name)) {
                auto* c = rules.find_net_class(name);
                if (c) clearance[n.name] = std::max(clearance[n.name], c->clearance_um.value_or(0));
                bool protect = o.impedance_classes.contains(name) || (c && !c->tuning_profile.empty());
                for (auto& ch : name)
                    if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
                for (auto tag : {"impedance", "ohm", "diff", "matched"})
                    protect |= name.find(tag) != std::string::npos;
                if (o.skip_protected_high_speed)
                    for (auto tag : {"high speed", "high_speed", "high-speed", "highspeed"})
                        protect |= name.find(tag) != std::string::npos;
                if (protect) protected_nets.insert(n.name);
            }
        }
        // Unknown conditions must never weaken a floor. Apply the largest applicable minimum.
        for (const auto& rule : rules.custom_rules)
            for (const auto& c : rule.constraints) {
                double v = c.min_um.value_or(0);
                if (c.kind == "hole_clearance")
                    hole = std::max(hole, v);
                else if (c.kind == "edge_clearance")
                    edge = std::max(edge, v);
                else if (c.kind.ends_with("clearance"))
                    base = std::max(base, v);
                else if (c.kind == "length" || c.kind == "skew" || c.kind == "delay" ||
                         c.kind == "impedance" || c.kind.starts_with("diff_pair_")) {
                    for (const auto& n : pcb.nets) {
                        // Only narrow the guard for an exact selector. A wildcard,
                        // negation or compound condition can cover other nets.
                        const auto& expr = rule.condition;
                        bool matches = true;
                        if (expr.find_first_of("*?") == expr.npos && std::count(expr.begin(), expr.end(), '\'') == 2 &&
                            expr.ends_with("'")) {
                            if (expr.starts_with("A.NetName == '")) matches = expr == "A.NetName == '" + n.name + "'";
                            if (expr.starts_with("A.NetClass == '")) {
                                matches = false;
                                for (const auto& name : rules.net_classes_for_net(n.name))
                                    matches |= expr == "A.NetClass == '" + name + "'";
                            }
                        }
                        if (matches) protected_nets.insert(n.name);
                    }
                }
            }
        drawings(pcb.root, nullptr);
        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            drawings(node, &fp);
            auto pads = node.find_all("pad");
            for (size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& p = fp.pads[i];
                auto pieces = detail::checked_pad_copper(p, pads.at(i));
                for (const auto& l : p.copper_layers) {
                    if (pieces.empty()) unsupported.insert(l);
                    for (const auto& s : pieces)
                        objects.push_back(
                            {s, Reason::ClearanceForeignPad, p.net_name, l, p.effective_clearance_um(fp).value_or(0)});
                }
                if (auto h = p.hole_shape_world()) objects.push_back({*h, Reason::ClearanceHole, p.net_name, ""});
            }
        }
        for (const auto& v : pcb.vias)
            for (const auto& l : v.span_layers) {
                if (!v.padstack_raw.empty()) unsupported.insert(l);
                objects.push_back(
                    {Shape::circle(v.position_um, v.size_um / 2), Reason::ClearanceForeignVia, v.net_name, l});
                objects.push_back({Shape::circle(v.position_um, v.drill_um / 2), Reason::ClearanceHole, v.net_name, l});
            }
        for (const auto& s : pcb.segments)
            objects.push_back({Shape::capsule(s.start_um, s.end_um, s.width_um / 2), Reason::ClearanceForeignTrack,
                               s.net_name, s.layer});
        for (const auto& a : pcb.arcs)
            objects.push_back({a, Reason::ClearanceForeignTrack, a.net_name, a.layer});
        for (const auto& z : pcb.zones) {
            for (const auto& l : z.layers) {
                if (z.is_keepout)
                    objects.push_back({z.area(), Reason::ClearanceKeepout, "", l});
                else if (z.filled_polygons.empty())
                    objects.push_back({z.area(), Reason::ClearanceForeignZone, z.net_name, l, z.clearance_um});
            }
            for (const auto& f : z.filled_polygons)
                objects.push_back(
                    {Shape::polygon(f.pts_um), Reason::ClearanceForeignZone, z.net_name, f.layer, z.clearance_um});
        }
        auto cuts = detail::read_edge_cuts(pcb);
        if (!cuts.notes.empty()) unsupported.insert("*");
        outline = std::move(cuts.segments);
        for (const auto& e : outline)
            objects.push_back({Shape::capsule(e.a, e.b, e.half_stroke_um), Reason::ClearanceBoardEdge, "", ""});
    }

    std::optional<Reason> check(const Copper& shape, const TeardropParityJunction& j, double margin) const {
        if (unsupported.contains("*") || unsupported.contains("*.Cu") || unsupported.contains(j.layer))
            return Reason::UnsupportedGeometry;
        // A connected candidate cannot leave its contour without crossing an edge.
        bool inside = outline.empty();
        auto p = j.contact_um;
        for (const auto& e : outline) {
            if ((e.a.y > p.y) != (e.b.y > p.y) && p.x < e.a.x + (p.y - e.a.y) * (e.b.x - e.a.x) / (e.b.y - e.a.y))
                inside = !inside;
        }
        if (!inside) return Reason::ClearanceBoardEdge;
        auto floor = [&](const std::string& net) { return clearance.contains(net) ? clearance.at(net) : 0.; };
        for (const auto& x : objects) {
            if (!x.net.empty() && x.net == j.net) continue;
            if (!x.layer.empty() && x.layer != "*.Cu" && x.layer != j.layer &&
                !(x.layer == "F&B.Cu" && (j.layer == "F.Cu" || j.layer == "B.Cu")))
                continue;
            double need = std::max({base, floor(x.net), floor(j.net), x.floor});
            if (x.reason == Reason::ClearanceHole) need = hole;
            if (x.reason == Reason::ClearanceBoardEdge) need = edge;
            if (gap(shape, x.shape) < need + std::max(10., margin)) return x.reason;
        }
        return {};
    }
};

struct Candidate {
    TeardropParityJunction j;
    const KiCadSegment* branch;
    const KiCadArc* arc;
    const Node* node;
    Vec2 center;
    double diameter;
    std::string footprint;
    bool round, enabled;
    Vec2 trunk{};
    double trunk_width = 0;
    int zone_connect = -1;
    const KiCadPad* pad = nullptr;
    Vec2 trunk_start{}, trunk_end{};
};

Vec2 circle_center(Vec2 a, Vec2 b, Vec2 c) {
    auto u = b - a, v = c - a;
    const double det = 2 * cross(u, v);
    require(std::abs(det) > 1e-9);
    return a + (normal(u) * dot(v, v) - normal(v) * dot(u, u)) * (1 / det);
}

Vec2 tangent(const KiCadArc& a, Vec2 at, bool reverse) {
    const auto c = circle_center(a.start_um, a.mid_um, a.end_um);
    bool clockwise = cross(a.mid_um - a.start_um, a.end_um - a.start_um) < 0;
    return unit(normal(at - c)) * (clockwise == reverse ? 1 : -1);
}

std::string mm(double um) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6) << um / 1000;
    return out.str();
}

std::string coord(Vec2 p) {
    return mm(p.x) + " " + mm(p.y);
}

bool same(Vec2 a, Vec2 b) {
    return norm(a - b) < 0.001;
}

std::vector<Candidate> candidates(const KiCadPcb& pcb, const Options& o, const std::set<std::string>& members) {
    auto visit = [&](std::vector<Candidate>& result, const KiCadSegment& s, const KiCadArc* arc, bool reverse) {
        if (s.net_name.empty() || members.contains(s.uuid) || s.length_um() < 0.001 || s.width_um <= 0) return;
        auto a = reverse ? s.end_um : s.start_um, b = reverse ? s.start_um : s.end_um;
        Vec2 u = arc ? tangent(*arc, a, reverse) : unit(b - a);
        auto add = [&](Target target, const std::string& uuid, const Node& node, Vec2 center, double diameter,
                       const std::string& ref, bool round, bool enabled) -> Candidate& {
            // Older boards acquire UUIDs on save. Base identity on stable geometry.
            auto key =
                s.layer + "|" + std::to_string(int(target)) + "|" + coord(center) + "|" + coord(a) + "|" + coord(b);
            if (arc) key += "|" + coord(arc->mid_um);
            auto id = deterministic_zone_uuid(s.net_name, key);
            TeardropParityJunction j{id, s.net_name, s.layer, uuid, s.uuid, target, a, u, 0, 0, 0, {}};
            return result.emplace_back(Candidate{j, &s, arc, &node, center, diameter, ref, round, enabled});
        };
        for (const auto& via : pcb.vias) {
            if (!via.spans_layer(s.layer) || via.net_name != s.net_name || norm(a - via.position_um) > via.size_um / 2)
                continue;
            bool enabled = via.via_type == "micro"     ? o.enable_microvias
                           : via.via_type == "through" ? o.enable_through_vias
                                                       : o.enable_blind_buried_vias;
            add(Target::Via, via.uuid, pcb.root.items.at(via.top_level_index), via.position_um, via.size_um, "", true,
                o.enable_vias && enabled);
        }
        for (const auto& fp : pcb.footprints) {
            auto nodes = pcb.root.items.at(fp.top_level_index).find_all("pad");
            for (size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& p = fp.pads[i];
                if (!p.on_layer(s.layer) || p.net_name != s.net_name) continue;
                auto pieces = detail::checked_pad_copper(p, nodes.at(i));
                if (std::none_of(pieces.begin(), pieces.end(),
                                 [&](const Shape& piece) { return point_in_shape(a, piece); }))
                    continue;
                bool round = p.pad_shape == "circle" || p.pad_shape == "oval";
                bool enabled = p.pad_type == "np_thru_hole" ? o.enable_npth_testpoints
                               : p.pad_type == "thru_hole"  ? (o.enable_pth_pads && o.enable_thru_hole_pads)
                                                            : o.enable_smd_pads;
                enabled &= o.enable_pads && (round ? o.enable_round_oval_pads : o.enable_rect_custom_pads);
                auto center = p.position_um + rotate(p.drill_offset_um, -p.rotation_deg);
                auto& c = add(Target::Pad, p.uuid, *nodes[i], center, std::min(p.size_um.x, p.size_um.y), fp.reference,
                              round, enabled);
                c.pad = &p;
                c.zone_connect = p.zone_connect.value_or(-1);
            }
        }
        if (arc) return;
        for (const auto& t : pcb.segments) {
            if (&s == &t || t.net_name != s.net_name || t.layer != s.layer || members.contains(t.uuid) ||
                t.length_um() < 0.001)
                continue;
            auto v = unit(t.end_um - t.start_um);
            auto& node = pcb.root.items.at(t.top_level_index);
            auto tee = [&](Vec2 start, Vec2 end) {
                auto& c = add(Target::TJunction, t.uuid, node, a, std::max(3 * s.width_um, t.width_um), "", false,
                              o.enable_t_junctions);
                c.trunk_start = start;
                c.trunk_end = end;
                c.trunk = unit(end - start);
                c.trunk_width = t.width_um;
            };
            if (same(a, t.start_um) || same(a, t.end_um)) {
                if (same(a, t.end_um)) v = v * (-1);
                if (t.width_um > s.width_um * o.width_change_min_ratio && dot(u, v) < -0.8660254)
                    add(Target::WidthChange, t.uuid, node, a, t.width_um, "", false, o.enable_width_changes);
                // KiCad can split a straight trunk at the branch endpoint.
                if (std::abs(cross(u, v)) < 1e-6) continue;
                for (const auto& other : pcb.segments) {
                    if (other.top_level_index <= t.top_level_index || &other == &s ||
                        other.layer != s.layer || other.net_name != s.net_name || members.contains(other.uuid) ||
                        other.width_um != t.width_um || other.length_um() < 0.001) continue;
                    const bool start = same(a, other.start_um);
                    if (!start && !same(a, other.end_um)) continue;
                    const auto far = start ? other.end_um : other.start_um;
                    if (dot(unit(far - a), v) < -0.999999) {
                        tee(same(a, t.start_um) ? t.end_um : t.start_um, far);
                        break;
                    }
                }
            } else if (dist_point_segment(a, t.start_um, t.end_um) < 0.001 && std::abs(cross(u, v)) > 1e-6)
                tee(t.start_um, t.end_um);
        }
    };
    const size_t paths = pcb.segments.size() + pcb.arcs.size();
    const auto workers = std::min<size_t>(2 * paths, std::clamp(o.threads, 1u, 32u));
    auto range = [&](size_t worker) {
        std::vector<Candidate> local;
        for (size_t i = worker * 2 * paths / workers; i < (worker + 1) * 2 * paths / workers; ++i) {
            auto index = i % paths;
            if (index < pcb.segments.size())
                visit(local, pcb.segments[index], nullptr, i >= paths);
            else {
                auto& arc = pcb.arcs[index - pcb.segments.size()];
                visit(local, arc, &arc, i >= paths);
            }
        }
        return local;
    };
    if (!workers) return {};
    std::vector<std::future<std::vector<Candidate>>> pending;
    for (size_t i = 1; i < workers; ++i)
        pending.push_back(std::async(std::launch::async, range, i));
    auto result = range(0);
    for (auto& future : pending) {
        auto more = future.get();
        result.insert(result.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    }
    return result;
}

bool in_pour(const KiCadPcb& pcb, const Candidate& c) {
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name != c.j.net || !z.on_layer(c.j.layer) ||
            native_drop(pcb.root.items.at(z.top_level_index)))
            continue;
        if (c.zone_connect == 0 || !z.contains(c.j.contact_um)) continue;
        // The outline alone proves nothing about a thermal relief or a void.
        for (const auto& f : z.filled_polygons)
            if (f.layer == c.j.layer && !f.is_island && point_in_polygon(c.j.contact_um, f.pts_um)) return true;
        if (z.filled_polygons.empty() &&
            (c.zone_connect == 2 ||
             (c.zone_connect < 0 &&
              (z.connect_pads_mode == "yes" ||
               (z.connect_pads_mode == "thru_hole_only" && c.j.target == Target::Pad && c.node->atom_at(2) == "smd")))))
            return true;
    }
    return false;
}

std::optional<Reason> scope(const KiCadPcb& pcb, const Candidate& c, const Options& o, const Scene& scene,
                            const KiCadDesignRules& rules, const std::string& existing = {}) {
    const auto& j = c.j;
    auto allowed = [](const auto& list, const std::string& name) { return list.empty() || list.contains(name); };
    if (!allowed(o.net_allowlist, j.net) || o.net_denylist.contains(j.net) ||
        !allowed(o.footprint_allowlist, c.footprint) || !allowed(o.allowed_layers, j.layer) ||
        (o.layer_scope == LayerScope::Explicit && o.allowed_layers.empty()) ||
        (o.layer_scope == LayerScope::OuterOnly && !pcb.is_outer_copper_layer(j.layer)) ||
        (o.layer_scope == LayerScope::InnerOnly && !pcb.is_inner_copper_layer(j.layer)) ||
        (o.region_bbox_um && !o.region_bbox_um->contains(j.contact_um)) ||
        (!allowed(o.selected_uuids, j.anchor_uuid) && !o.selected_uuids.contains(j.track_uuid) &&
         !o.selected_uuids.contains(existing) && !o.selected_uuids.contains(j.id)))
        return Reason::OutOfScope;
    auto classes = rules.net_classes_for_net(j.net);
    if (!o.net_class_allowlist.empty() && std::none_of(classes.begin(), classes.end(), [&](const auto& name) {
            return o.net_class_allowlist.contains(name);
        }))
        return Reason::OutOfScope;
    if (!o.allow_on_high_speed && scene.protected_nets.contains(j.net)) return Reason::ProtectedHighSpeedNet;
    if (!c.enabled) return Reason::Disabled;
    return {};
}

struct Dimensions {
    double length, width;
};

Dimensions dimensions(const Candidate& c, const Options& o) {
    double d = c.diameter;
    if (o.sizing == TeardropSizingMode::PercentageOfDiameter)
        return {d * o.length_percent / 100, d * o.width_percent / 100};
    if (o.sizing == TeardropSizingMode::AbsoluteDimension) return {o.length_mm * 1000, o.width_mm * 1000};
    return {std::min(d * o.best_length_ratio, o.max_length_mm * 1000),
            std::min(d * o.best_width_ratio, o.max_width_mm * 1000)};
}

double available(const KiCadPcb& pcb, const Candidate& c, const Options& o) {
    if (c.arc) return c.arc->length_um();
    double length = c.branch->length_um();
    auto end = c.j.contact_um + c.j.tangent * length;
    if (o.allow_two_segments)
        for (const auto& s : pcb.segments) {
            if (&s == c.branch || s.layer != c.j.layer || s.net_name != c.j.net || s.width_um != c.branch->width_um)
                continue;
            if (!same(s.start_um, end) && !same(s.end_um, end)) continue;
            auto next = same(s.start_um, end) ? s.end_um : s.start_um;
            if (dot(next - end, c.j.tangent) > 0 && std::abs(cross(next - end, c.j.tangent)) < 0.001)
                return length + norm(next - end);
        }
    return length;
}

struct Side {
    Vec2 base, mid, tip;
    Points edge;
};

// Work on the stroke centreline. For a round land of effective radius R,
// |tip + r*n - land| = R + r. Squaring cancels r². For a trunk the
// corresponding constraint is the signed distance to its supporting line.
std::optional<Side> fillet(const Candidate& c, const Options& o, double sign, double length, double half) {
    const double w = c.branch->width_um / 2;
    const double stroke = o.style == Style::Zone ? 0 : w;
    const bool tee = c.j.target == Target::TJunction;
    const bool curved = o.style == Style::Arc || (o.style == Style::Zone && o.curved_edges);
    Vec2 u = c.j.tangent;
    auto tip = c.j.contact_um + u * length;
    if (c.arc) {
        bool reverse = same(c.j.contact_um, c.arc->end_um);
        double t = length / c.arc->length_um();
        tip = c.arc->point_at(reverse ? 1 - t : t);
        u = tangent(*c.arc, tip, reverse);
    }
    auto n = normal(u) * sign;
    tip = tip + n * (w - stroke);
    auto a = tip - c.center;
    double R = half - stroke;
    Vec2 base, mid;
    if (tee) {
        auto m = normal(c.trunk);
        if (dot(m, u) < 0) m = m * (-1);
        double offset = c.trunk_width / 2 - stroke;
        double radius = (dot(a, m) - offset) / (1 - dot(m, n));
        if (radius <= 0 || !std::isfinite(radius)) return {};
        if (curved) {
            // Restrict the reach along the trunk by moving the tangent point
            // back along the branch. Both tangent constraints still hold.
            double reach = std::abs(dot(a + n * radius, c.trunk));
            double limit = std::max(half - stroke, 1.);
            if (reach > limit) {
                double delta = reach - limit;
                tip = tip - u * delta;
                radius = (dot(tip - c.center, m) - offset) / (1 - dot(m, n));
                if (radius <= 0) return {};
            }
            auto center = tip + n * radius;
            base = center - m * radius;
            mid = center - unit(n + m) * radius;
        } else {
            base = c.center + m * offset + c.trunk * (dot(c.trunk, n) > 0 ? R : -R);
        }
        const auto along = dot(base - c.trunk_start, c.trunk);
        if (along < 0 || along > norm(c.trunk_end - c.trunk_start) || dot(tip - c.center, u) <= 0) return {};
    } else {
        double d2 = dot(a, a);
        if (d2 <= R * R || R <= 0) return {};
        if (curved) {
            double denom = 2 * (R - dot(a, n));
            if (denom <= 0) return {};
            double r = (d2 - R * R) / denom;
            auto center = tip + n * r;
            auto radial = unit(center - c.center);
            base = c.center + radial * R;
            mid = center - unit(n + radial) * r;
        } else {
            // Tangent from the neck to the circular land, reduced by the pen radius.
            base = c.center + (a * R + normal(a) * (sign * std::sqrt(d2 - R * R))) * (R / d2);
        }
    }
    Side side{snap(base), snap(mid), snap(tip), {}};
    if (!std::isfinite(norm(base) + norm(mid) + norm(tip)) || same(side.base, side.tip)) return {};
    side.edge.push_back(side.base);
    if (curved) {
        if (std::abs(cross(side.mid - side.base, side.tip - side.base)) < 1e-6) return {};
        KiCadArc arc;
        arc.start_um = side.base;
        arc.mid_um = side.mid;
        arc.end_um = side.tip;
        if (o.style == Style::Zone)
            for (int i = 1; i < o.curved_edge_steps; ++i)
                side.edge.push_back(snap(arc.point_at(double(i) / o.curved_edge_steps)));
    }
    side.edge.push_back(side.tip);
    return side;
}

struct Proposal {
    std::vector<Copper> copper;
    std::vector<AltiumTeardropRecord> overlay;
    std::string text;
};

std::string member_id(const std::string& id, int i) {
    return deterministic_zone_uuid(id, "teardrop-side", i);
}

std::optional<Reason> propose(const KiCadPcb& pcb, const Candidate& c, const Options& o, const Scene& scene,
                              Dimensions left, Dimensions right, Proposal& proposal) {
    auto l = fillet(c, o, 1, left.length, left.width / 2), r = fillet(c, o, -1, right.length, right.width / 2);
    if (!l || !r) return Reason::InvalidGeometry;
    auto& j = c.j;
    auto emit = [&](auto p, const std::string& id) {
        p.layer = j.layer;
        p.net = j.net;
        p.net_index = c.branch->net_id;
        p.unique_id = id;
        proposal.overlay.push_back(
            {j.id, j.target, o.style, o.sizing, o.length_percent, o.width_percent, std::move(p), {}});
    };
    auto accept = [&](Copper shape) {
        auto reason = scene.check(shape, j, o.clearance_margin_um);
        if (!reason) proposal.copper.push_back(std::move(shape));
        return reason;
    };
    if (o.style == Style::Zone) {
        GeneratedTeardrop td;
        td.net_name = j.net;
        td.layer = j.layer;
        td.zone_uuid = j.id;
        auto& poly = td.polygon_um;
        poly = l->edge;
        poly.insert(poly.end(), r->edge.rbegin(), r->edge.rend());
        poly.push_back(snap(c.center));
        for (size_t i = 0; i < poly.size(); ++i) {
            auto next = (i + 1) % poly.size();
            if (same(poly[i], poly[next])) return Reason::InvalidGeometry;
            for (size_t k = i + 2; k < poly.size(); ++k)
                if ((k + 1) % poly.size() != i &&
                    segments_intersect(poly[i], poly[next], poly[k], poly[(k + 1) % poly.size()]))
                    return Reason::InvalidGeometry;
        }
        if (auto reason = accept(Shape::polygon(poly))) return reason;
        AltiumRegion region;
        region.is_teardrop = true;
        region.outline_um = poly;
        emit(region, j.id);
        auto text =
            format_kicad_teardrop_zone(td, pcb.uses_named_nets, c.branch->net_id, 30001, pcb.indent, pcb.newline);
        if (j.target == Target::TJunction || j.target == Target::WidthChange) {
            text.replace(text.find("$teardrop_padvia$"), 17, "$teardrop_trackend$");
            text.replace(text.find("(type padvia)"), 13, "(type track_end)");
        }
        proposal.text = pcb.newline + text;
    } else {
        std::string members;
        int i = 0;
        for (auto* s : {&*l, &*r}) {
            const auto id = member_id(j.id, i++);
            const double width = std::round(c.branch->width_um * 1000) / 1000;
            std::string body = "(start " + coord(s->base) + ") ";
            if (o.style == Style::Arc) {
                KiCadArc arc;
                arc.start_um = s->base;
                arc.mid_um = s->mid;
                arc.end_um = s->tip;
                arc.width_um = width;
                if (auto reason = accept(arc)) return reason;
                AltiumArc p;
                p.center_um = circle_center(s->base, s->mid, s->tip);
                p.radius_um = norm(s->base - p.center_um);
                auto angle = [&](Vec2 pt) {
                    auto v = pt - p.center_um;
                    return std::atan2(v.y, v.x) * 180 / std::numbers::pi;
                };
                p.start_angle_deg = angle(s->base);
                p.end_angle_deg = angle(s->tip);
                if (cross(s->mid - s->base, s->tip - s->base) < 0) std::swap(p.start_angle_deg, p.end_angle_deg);
                p.width_um = width;
                emit(p, id);
                body = "(arc " + body + "(mid " + coord(s->mid) + ") ";
            } else {
                if (auto reason = accept(Shape::capsule(s->base, s->tip, width / 2))) return reason;
                AltiumTrack p;
                p.start_um = s->base;
                p.end_um = s->tip;
                p.width_um = width;
                emit(p, id);
                body = "(segment " + body;
            }
            auto net = pcb.uses_named_nets ? quote_kicad_string(j.net) : std::to_string(c.branch->net_id);
            proposal.text += pcb.newline + pcb.indent + body + "(end " + coord(s->tip) + ") (width " + mm(width) +
                             ") (layer " + quote_kicad_string(j.layer) + ") (net " + net + ") (uuid " +
                             quote_kicad_string(id) + "))";
            members += " " + quote_kicad_string(id);
        }
        proposal.text += pcb.newline + pcb.indent + "(group \"HyperRoute Teardrop " + j.id + "\" (uuid " +
                         quote_kicad_string(j.id) + ") (members" + members + "))";
    }
    return {};
}

std::optional<Reason> fit(const KiCadPcb& pcb, Candidate& c, const Options& o, Scene& scene, TeardropParityPreview& out,
                          std::string& append) {
    const double w = c.branch->width_um;
    if (c.diameter <= 0) return Reason::InvalidGeometry;
    if (c.j.target != Target::TJunction && o.only_when_needed && w >= c.diameter * o.filter_ratio)
        return Reason::FilterRatio;
    if ((c.j.target == Target::Pad || c.j.target == Target::Via) && o.prefer_zone_connections && !o.td_onpadinzone &&
        in_pour(pcb, c))
        return Reason::ZoneConnection;
    auto size = dimensions(c, o);
    double min_length = std::max(0.01, o.min_length_mm * 1000);
    double min_width = std::max(w + 0.01, o.min_width_mm * 1000);
    if (min_length > o.max_length_mm * 1000 || min_width > o.max_width_mm * 1000)
        return Reason::InvalidGeometry;
    size.length = std::min(size.length, o.max_length_mm * 1000);
    size.width = std::min(size.width, o.max_width_mm * 1000);
    if (size.width <= w && o.min_width_mm * 1000 <= w) return Reason::TooNarrow;
    size.width = std::max(size.width, min_width);
    if (c.j.target != Target::TJunction) {
        if (min_width > c.diameter) return Reason::TooNarrow;
        size.width = std::min(size.width, c.diameter);
    }
    size.length = std::max(size.length, min_length);
    // Length is measured beyond the land. Follow the routed centreline to the neck.
    double reach = available(pcb, c, o);
    double inset =
        c.j.target == Target::TJunction ? c.trunk_width / (2 * std::abs(cross(c.trunk, c.j.tangent))) : c.diameter / 2;
    if (c.pad || c.j.target == Target::Via) {
        // Intersect the outgoing route with the actual rotated copper. In particular
        // an oval's long axis and a drill offset can move the exit substantially.
        auto pieces = c.pad ? detail::checked_pad_copper(*c.pad, c.node)
                            : std::vector<Shape>{Shape::circle(c.center, c.diameter / 2)};
        double lo = 0, hi = reach;
        for (int i = 0; i < 48; ++i) {
            double t = (lo + hi) / 2;
            Vec2 p = c.j.contact_um + c.j.tangent * t;
            if (c.arc) p = c.arc->point_at(same(c.j.contact_um, c.arc->start_um) ? t / reach : 1 - t / reach);
            if (std::any_of(pieces.begin(), pieces.end(), [&](const auto& part) { return point_in_shape(p, part); }))
                lo = t;
            else
                hi = t;
        }
        inset = std::round(lo * 1000) / 1000;
    }
    double room = reach - inset;
    bool adjust = o.adjust_to_fit || o.force_teardrops;
    if (room < min_length || (!adjust && room < size.length)) return Reason::TooShort;
    min_length += inset;
    Dimensions full{std::min(size.length, room) + inset, size.width};
    std::optional<Reason> reason;
    auto attempt = [&](Dimensions left, Dimensions right) {
        Proposal proposal;
        reason = propose(pcb, c, o, scene, left, right, proposal);
        if (reason) return false;
        c.j.length_um = std::max(left.length, right.length) - inset;
        c.j.left_width_um = left.width / 2;
        c.j.right_width_um = right.width / 2;
        if (left.width != right.width || left.length != right.length)
            ++out.fitted_shrunk_asymmetric;
        else if (left.width != full.width || left.length != full.length || room < size.length)
            ++out.fitted_shrunk_symmetric;
        else
            ++out.fitted_full_size;
        ++out.added;
        for (auto& shape : proposal.copper)
            scene.objects.push_back({std::move(shape), Reason::ClearanceForeignTrack, c.j.net, c.j.layer});
        out.overlay.insert(out.overlay.end(), proposal.overlay.begin(), proposal.overlay.end());
        append += proposal.text;
        return true;
    };
    if (attempt(full, full)) return {};
    if (!adjust || reason == Reason::UnsupportedGeometry) return reason;
    const int steps = o.force_teardrops ? 64 : 16;
    // Try both one-sided fits before touching the unobstructed side.
    for (bool asymmetric : {true, false}) {
        if (asymmetric && !o.allow_asymmetric_fit) continue;
        for (int i = steps - 1; i >= 0; --i) {
            const double f = double(i) / steps;
            Dimensions small{min_length + (full.length - min_length) * f, min_width + (full.width - min_width) * f};
            if (asymmetric ? (attempt(small, full) || attempt(full, small)) : attempt(small, small)) return {};
        }
    }
    return reason;
}

struct Existing {
    std::string id, net, layer;
    std::vector<const Node*> nodes;
    const KiCadZone* zone = nullptr;
    bool frozen() const {
        return std::any_of(nodes.begin(), nodes.end(), [](auto* n) { return locked(*n); });
    }
};

std::vector<Existing> existing_drops(const KiCadPcb& pcb, std::set<std::string>& members) {
    std::vector<Existing> result;
    for (const auto& z : pcb.zones) {
        auto& node = pcb.root.items.at(z.top_level_index);
        if (native_drop(node) && !z.layers.empty())
            result.push_back({z.uuid, z.net_name, z.layers.front(), {&node}, &z});
    }
    std::map<std::string, const KiCadSegment*> tracks;
    for (auto& t : pcb.segments)
        tracks[t.uuid] = &t;
    for (auto& a : pcb.arcs)
        tracks[a.uuid] = &a;
    for (auto* group : pcb.root.find_all("group")) {
        auto id = scalar(*group, "uuid");
        auto* list = group->find("members");
        if (!list || list->size() != 3 || group->items.at(1).is_list ||
            group->atom_at(1) != "HyperRoute Teardrop " + id)
            continue;
        std::set<std::string> ids{member_id(id, 0), member_id(id, 1)};
        if (ids != std::set<std::string>{list->atom_at(1), list->atom_at(2)} || !tracks.contains(*ids.begin()) ||
            !tracks.contains(*ids.rbegin()))
            continue;
        auto& t = *tracks.at(*ids.begin());
        const auto& other = *tracks.at(*ids.rbegin());
        if (t.net_name != other.net_name || t.layer != other.layer)
            throw std::invalid_argument("The two teardrop sides must use the same net and layer.");
        Existing e{id, t.net_name, t.layer, {group}};
        for (const auto& uuid : ids) {
            members.insert(uuid);
            e.nodes.push_back(&pcb.root.items.at(tracks.at(uuid)->top_level_index));
        }
        result.push_back(e);
    }
    return result;
}

bool matches(const Existing& e, const Candidate& c) {
    if (e.net != c.j.net || e.layer != c.j.layer) return false;
    if (e.id == c.j.id) return true;
    if (!e.zone) return false;
    // Native zones can end just inside the land. Probe along the outgoing route.
    const auto* td = e.nodes.front()->find("attr")->find("teardrop");
    const bool track = c.j.target == Target::TJunction || c.j.target == Target::WidthChange;
    if ((scalar(*td, "type") == "track_end" || scalar(*td, "type") == "trackend") != track) return false;
    for (double f : {0.25, 0.5, 0.75, 1.0})
        if (e.zone->contains(c.j.contact_um + c.j.tangent * (c.diameter * f))) return true;
    return false;
}

bool replace_checked(std::string& live, const std::string& from, const std::string& to, const std::string& from_hash,
                     const std::string& to_hash) {
    if (live != from || input_sha256(live) != from_hash || input_sha256(to) != to_hash) return false;
    std::string copy = to;
    live.swap(copy);
    return true;
}
} // namespace

std::set<std::string> teardrop_members(const KiCadPcb& pcb) {
    std::set<std::string> members;
    existing_drops(pcb, members);
    return members;
}

TeardropParityOptions parse_teardrop_options(std::string_view settings, Options o) {
    while (!settings.empty()) {
        const auto end = settings.find(',');
        const auto item = settings.substr(0, end);
        const auto eq = item.find('=');
        const std::string key(item.substr(0, eq));
        auto bad = [&] { return std::invalid_argument("Invalid teardrop setting for " + key); };
        if (eq == item.npos || eq + 1 == item.size() || end == settings.size() - 1) throw bad();
        auto value = item.substr(eq + 1);
        auto number = [&](std::string_view text) {
            std::istringstream in{std::string(text)};
            in.imbue(std::locale::classic());
            double x;
            if (!(in >> x) || !in.eof() || !std::isfinite(x)) throw bad();
            return x;
        };
        auto choice = [&](std::initializer_list<std::string_view> names) {
            std::string lower;
            for (char c : value)
                if (c != '_') lower += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c);
            int index = 0;
            for (auto name : names) {
                if (name == lower) return index;
                ++index;
            }
            throw bad();
        };
        if (auto f = numbers.find(key); f != numbers.end()) {
            const bool mil = key.ends_with("_mm") && value.ends_with("mil");
            if (mil) value.remove_suffix(3);
            else if (key.ends_with("_mm") && value.ends_with("mm")) value.remove_suffix(2);
            const auto x = number(value) * (mil ? 0.0254 : 1);
            // The parameter can raise a clearance floor. It cannot reduce it.
            if (key.ends_with("_um") && x < o.*f->second) throw bad();
            o.*f->second = x;
        } else if (auto flag = switches.find(key); flag != switches.end()) {
            if (value == "yes" || value == "true") o.*flag->second = true;
            else if (value == "no" || value == "false") o.*flag->second = false;
            else throw bad();
        } else if (auto list = sets.find(key); list != sets.end()) {
            while (true) {
                const auto pos = value.find(';');
                if (pos == 0 || value.empty()) throw bad();
                (o.*list->second).emplace(value.substr(0, pos));
                if (pos == value.npos) break;
                value.remove_prefix(pos + 1);
            }
        } else if (key == "operation") {
            o.operation = TeardropOperation(choice({"add", "update", "remove"}));
        } else if (key == "style") {
            o.style = value == "SolidRegion" || value == "solid_region" ? Style::Zone : Style(choice({"zone", "arc", "track"}));
        } else if (key == "sizing") {
            o.sizing = TeardropSizingMode(choice({"ratioclamped", "percentageofdiameter", "absolutedimension"}));
        } else if (key == "layer_scope") {
            o.layer_scope = LayerScope(choice({"allcopper", "outeronly", "inneronly", "explicit"}));
        } else if (key == "region_bbox_um") {
            Box b;
            for (auto* coordinate : {&b.x0, &b.y0, &b.x1}) {
                const auto pos = value.find(':');
                if (pos == value.npos) throw bad();
                *coordinate = number(value.substr(0, pos));
                value.remove_prefix(pos + 1);
            }
            b.y1 = number(value);
            if (b.empty()) throw bad();
            o.region_bbox_um = b;
        } else if (key == "curved_edge_steps") {
            const double steps = number(value);
            if (steps < 1 || steps > 1024 || std::floor(steps) != steps) throw bad();
            o.curved_edge_steps = static_cast<int>(steps);
        } else throw bad();
        o.explicit_keys.insert(key);
        if (end == settings.npos) break;
        settings.remove_prefix(end + 1);
    }
    validate(o);
    return o;
}

std::vector<AltiumTeardropRecord> TeardropParityPreview::altium_records(Vec2 origin) const {
    auto result = overlay;
    auto convert = [&](Vec2& p) { p = {p.x - origin.x, origin.y - p.y}; };
    for (auto& record : result) {
        std::visit(
            [&](auto& p) {
                using T = std::decay_t<decltype(p)>;
                if constexpr (std::is_same_v<T, AltiumRegion>) {
                    for (auto& v : p.outline_um)
                        convert(v);
                    for (auto& hole : p.voids_um)
                        for (auto& v : hole)
                            convert(v);
                } else if constexpr (std::is_same_v<T, AltiumTrack>) {
                    convert(p.start_um);
                    convert(p.end_um);
                } else {
                    convert(p.center_um);
                    // Reflection reverses the sense of a positive sweep.
                    std::swap(p.start_angle_deg, p.end_angle_deg);
                    p.start_angle_deg = -p.start_angle_deg;
                    p.end_angle_deg = -p.end_angle_deg;
                }
            },
            record.primitive);
    }
    return result;
}

TeardropPlanResult teardrop_report(const TeardropParityPreview& preview, const Options& options) {
    TeardropPlanResult report;
    report.options = options;
    report.teardrops_generated = static_cast<int>(preview.added);
    report.junctions_evaluated = static_cast<int>(preview.junctions.size());
    report.notes.push_back("Removed " + std::to_string(preview.removed) + " teardrops.");
    report.notes.push_back("Reduced " + std::to_string(preview.shrunk()) + " teardrops.");
    for (const auto& j : preview.junctions) {
        const auto kind = j.target == Target::Via ? TeardropAnchorKind::Via :
                          j.target == Target::Pad ? TeardropAnchorKind::Pad :
                          j.target == Target::TJunction ? TeardropAnchorKind::Tee : TeardropAnchorKind::WidthChange;
        if (j.skip) {
            using Skip = TeardropSkipReason;
            Skip reason = Skip::Disabled;
            std::string detail;
            switch (*j.skip) {
                case Reason::ExistingTeardrop: reason = Skip::ExistingTeardrop; ++report.skipped_existing; break;
                case Reason::FilterRatio: reason = Skip::FilterRatio; ++report.skipped_by_filter_ratio; break;
                case Reason::TooShort: reason = Skip::TooShort; ++report.skipped_too_short; break;
                case Reason::ClearanceForeignPad: reason = Skip::ClearanceForeignPad; break;
                case Reason::ClearanceForeignTrack: reason = Skip::ClearanceForeignTrack; break;
                case Reason::ClearanceForeignVia: reason = Skip::ClearanceForeignVia; break;
                case Reason::ClearanceForeignZone: reason = Skip::ClearanceForeignZone; break;
                case Reason::ClearanceHole: reason = Skip::ClearanceHole; break;
                case Reason::ClearanceKeepout: reason = Skip::ClearanceKeepout; break;
                case Reason::ClearanceBoardEdge: reason = Skip::ClearanceBoardEdge; break;
                case Reason::ClearanceGraphicCopper: reason = Skip::ClearanceGraphicCopper; break;
                case Reason::ProtectedHighSpeedNet: detail = "Protected signal"; break;
                case Reason::ZoneConnection: detail = "Same-net zone"; break;
                case Reason::OutOfScope: detail = "Outside scope"; break;
                case Reason::Locked: detail = "Locked"; break;
                case Reason::Disabled: detail = "Disabled"; break;
                default: reason = Skip::InvalidGeometry; break;
            }
            if (reason == Skip::Disabled) ++report.skipped_disabled;
            if (*j.skip >= Reason::ClearanceForeignPad) ++report.skipped_for_clearance;
            report.skipped.push_back({kind, {}, {}, j.anchor_uuid, j.net, j.layer, j.contact_um, reason, 0, 0, detail});
            continue;
        }
        GeneratedTeardrop td;
        td.anchor_kind = kind;
        td.net_name = j.net;
        td.layer = j.layer;
        td.anchor_uuid = j.anchor_uuid;
        td.zone_uuid = j.id;
        td.anchor_pos_um = j.contact_um;
        td.length_um = j.length_um;
        td.base_width_um = j.left_width_um + j.right_width_um;
        td.curved = options.style == Style::Arc || (options.style == Style::Zone && options.curved_edges);
        if (kind == TeardropAnchorKind::Pad) ++report.pad_teardrops_generated;
        if (kind == TeardropAnchorKind::Via) ++report.via_teardrops_generated;
        report.generated.push_back(std::move(td));
    }
    return report;
}

bool TeardropParityPreview::apply(std::string& live) const {
    return replace_checked(live, before, after, before_sha256, after_sha256);
}
bool TeardropParityPreview::undo(std::string& live) const {
    return replace_checked(live, after, before, after_sha256, before_sha256);
}

TeardropParityPreview TeardropPropertiesDialog::preview(std::string_view live, const KiCadDesignRules* rules) const {
    return preview_teardrops(live, options, rules);
}

TeardropParityPreview preview_teardrops(std::string_view live, const Options& options,
                                        const KiCadDesignRules* supplied) {
    validate(options);
    auto pcb = read_kicad_pcb(live, UnknownBoardToken::Preserve);
    Json setup;
    KiCadDesignRules project;
    if (!options.project_json.empty()) {
        Json doc;
        std::string error;
        require(detail::StrictJsonParser(options.project_json).parse(doc, error));
        setup = doc.obj_val["board"].obj_val["design_settings"];
        if (!supplied) project = parse_kicad_project_rules(options.project_json);
    }
    const auto& rules = supplied ? *supplied : project;
    Scene scene(pcb, options, rules);
    TeardropParityPreview out;
    out.before = live;
    out.before_sha256 = input_sha256(live);
    std::set<std::string> members;
    auto existing = existing_drops(pcb, members);
    auto work = candidates(pcb, options, members);
    std::map<size_t, size_t> remove;
    std::map<std::string, Reason> blocked;
    std::map<std::string, std::vector<size_t>> replacements;
    std::set<std::string> selected;
    for (const auto& e : existing) {
        auto match = std::find_if(work.begin(), work.end(), [&](const Candidate& c) { return e.id == c.j.id; });
        // A copied ID must not move copper from a different net or layer.
        if (match != work.end() && (e.net != match->j.net || e.layer != match->j.layer))
            throw std::invalid_argument("The teardrop ID refers to a different net or layer.");
        if (match == work.end())
            match = std::find_if(work.begin(), work.end(), [&](const Candidate& c) { return matches(e, c); });
        if (match == work.end()) {
            if (options.operation != TeardropOperation::Remove) continue;
            const bool all_targets = options.enable_vias && options.enable_microvias &&
                options.enable_through_vias && options.enable_blind_buried_vias && options.enable_pads &&
                options.enable_pth_pads && options.enable_smd_pads && options.enable_rect_custom_pads &&
                options.enable_round_oval_pads && options.enable_t_junctions && options.enable_width_changes;
            if (!all_targets && !options.selected_uuids.contains(e.id)) continue;
            // An orphan has no reliable pad or footprint identity. Restrict removal to
            // explicit selection or a whole-board operation.
            if (e.frozen() || !options.footprint_allowlist.empty() ||
                options.region_bbox_um || !options.net_class_allowlist.empty() ||
                (!options.selected_uuids.empty() && !options.selected_uuids.contains(e.id)) ||
                (!options.net_allowlist.empty() && !options.net_allowlist.contains(e.net)) ||
                options.net_denylist.contains(e.net) ||
                (options.layer_scope == LayerScope::OuterOnly && !pcb.is_outer_copper_layer(e.layer)) ||
                (options.layer_scope == LayerScope::InnerOnly && !pcb.is_inner_copper_layer(e.layer)) ||
                (options.layer_scope == LayerScope::Explicit && options.allowed_layers.empty()) ||
                (!options.allowed_layers.empty() && !options.allowed_layers.contains(e.layer)) ||
                (!options.allow_on_high_speed && scene.protected_nets.contains(e.net)))
                continue;
        } else {
            if (scope(pcb, *match, options, scene, rules, e.id)) continue;
            selected.insert(match->j.id);
            if (e.frozen() || options.operation == TeardropOperation::Add) {
                blocked[match->j.id] = e.frozen() ? Reason::Locked : Reason::ExistingTeardrop;
                continue;
            }
        }
        for (auto* n : e.nodes) {
            auto start = n->byte_start;
            // Reclaim only the indentation emitted with our own primitives.
            auto prefix = pcb.newline + pcb.indent;
            if (match != work.end() && match->j.id == e.id && start >= prefix.size() &&
                live.substr(start - prefix.size(), prefix.size()) == prefix)
                start -= prefix.size();
            remove[start] = n->byte_end;
            if (options.operation == TeardropOperation::Update) replacements[match->j.id].push_back(start);
        }
        ++out.removed;
    }
    std::string append;
    Options defaults = options;
    defaults.project_json.clear();
    defaults.imported.clear();
    std::set<std::string> seen;
    for (auto& c : work) {
        if (options.operation == TeardropOperation::Remove) break;
        auto& j = c.j;
        auto o = defaults;
        bool enabled = true;
        bool track = j.target == Target::TJunction || j.target == Target::WidthChange;
        if (o.board_setup) {
            inherit(o, setup, track ? "td_track_end" : c.round ? "td_round_shape" : "td_rect_shape", enabled);
            if (auto* node = pcb.root.find("setup")) enabled = local_options(o, *node, enabled);
            // Job values override board defaults. A local pad or via can still opt out.
            for (const auto& key : defaults.explicit_keys) {
                if (auto n = numbers.find(key); n != numbers.end()) o.*n->second = defaults.*n->second;
                if (auto b = switches.find(key); b != switches.end()) o.*b->second = defaults.*b->second;
                if (key == "curved_edge_steps") o.curved_edge_steps = defaults.curved_edge_steps;
            }
            if (track)
                enabled &= j.target == Target::TJunction ? o.enable_t_junctions : o.enable_width_changes;
            else if (c.pad) {
                enabled &= c.round || o.enable_rect_custom_pads;
                if (c.pad->pad_type == "thru_hole") enabled &= o.enable_pth_pads;
                else if (c.pad->pad_type != "np_thru_hole") enabled &= o.enable_smd_pads;
            } else
                enabled &= o.enable_vias;
        }
        if (!selected.contains(j.id)) j.skip = scope(pcb, c, o, scene, rules);
        if (!j.skip && !local_options(o, *c.node, enabled)) j.skip = Reason::Disabled;
        validate(o);
        if (!j.skip && blocked.contains(j.id)) j.skip = blocked.at(j.id);
        if (!j.skip && (!seen.insert(j.id).second || has_teardrop(options.imported, j.id)))
            j.skip = Reason::ExistingTeardrop;
        if (!j.skip) j.skip = fit(pcb, c, o, scene, out, append);
        if (j.skip) {
            ++out.skipped;
            // Keep the previous copper when a replacement does not fit.
            if (auto old = replacements.find(j.id); old != replacements.end() && !has_teardrop(out.overlay, j.id)) {
                for (auto start : old->second) remove.erase(start);
                replacements.erase(old);
                --out.removed;
            }
        }
        out.junctions.push_back(j);
    }
    // Native teardrops are normally regenerated from project defaults on
    // refill. Preserve the checked polygons, including asymmetric and T fits.
    // Only replace the value atom so surrounding formatting survives.
    std::string setting;
    size_t setting_at = std::string::npos;
    if (out.added && options.style == Style::Zone) {
        const auto* general = pcb.root.find("general");
        const auto* legacy = general ? general->find("legacy_teardrops") : nullptr;
        if (!legacy || legacy->atom_at(1) != "yes") {
            out.enabled_legacy_teardrops = true;
            if (legacy) {
                const auto& value = legacy->items.at(1);
                setting_at = value.byte_start;
                remove[setting_at] = value.byte_end;
                setting = "yes";
            } else if (general) {
                setting_at = general->byte_end - 1;
                remove[setting_at] = setting_at;
                setting = " (legacy_teardrops yes)";
            } else
                append = pcb.newline + pcb.indent + "(general (legacy_teardrops yes))" + append;
        }
    }
    size_t cursor = 0;
    for (auto [start, end] : remove) {
        out.after.append(live.substr(cursor, start - cursor));
        if (start == setting_at) out.after += setting;
        cursor = end;
    }
    size_t close = pcb.root.byte_end - 1;
    out.after.append(live.substr(cursor, close - cursor));
    out.after += append;
    out.after.append(live.substr(close));
    out.after_sha256 = input_sha256(out.after);
    return out;
}
} // namespace kr
