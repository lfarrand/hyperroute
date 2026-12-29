// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "router_surface.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "kr/ses_reader.hpp"
#include "kr/via_spans.hpp"
#include "strict_json.hpp"

namespace kr::detail {
namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(std::string("--route-surface: ") + reason);
}

// The DSN harness can omit only a creepage proxy. Apply every minimum to the
// full board, even when a layer or condition would restrict the original rule.
void custom_minima(std::string_view text, double& air, double surface) {
    if (text.empty()) return;
    std::size_t expected = 0;
    for (const auto& form : parse_kicad_sexpr_list(text)) {
        if (form.head() == "version") continue;
        require(form.head() == "rule", "Unknown custom rule form.");
        const auto constraints = form.find_all("constraint");
        require(!constraints.empty(), "A custom rule has no constraint.");
        for (const auto* c : constraints) {
            require(c->size() == 3 && c->items[2].head() == "min" && c->items[2].size() == 2,
                    "Each custom rule must have a minimum only.");
            ++expected;
        }
    }
    std::vector<std::string> warnings, errors;
    const auto rules = parse_dru_rules(text, &warnings, &errors);
    require(errors.empty() && warnings.empty(), "Cannot read all custom rules.");
    std::size_t count = 0;
    for (const auto& rule : rules) {
        for (const auto& c : rule.constraints) {
            require(c.min_um && std::isfinite(*c.min_um) && *c.min_um > 0, "Invalid custom minimum.");
            if (c.kind == "clearance") air = std::max(air, *c.min_um);
            else require(c.kind == "creepage" && surface >= *c.min_um,
                         "Only clearance and creepage minima within the surface contract are supported.");
            ++count;
        }
    }
    require(count == expected, "A custom rule has no checked minimum.");
}

Vec2 native(Vec2 p) { return {p.x, -p.y}; }

// The two writers can start a ring at different corners or reverse it.
// Allow the same 0.5 um DSN coordinate rounding as native track reconciliation.
bool same_ring(const std::vector<Vec2>& dsn, const std::vector<Vec2>& pcb) {
    const auto n = dsn.size();
    if (n < 3 || n != pcb.size()) return false;
    for (std::size_t start = 0; start < n; ++start) {
        for (auto step : {std::size_t{1}, n - 1}) {
            std::size_t i = 0;
            for (; i < n; ++i) {
                const Vec2 d = native(dsn[i]) - pcb[(start + i * step) % n];
                if (!(std::abs(d.x) <= 0.5 && std::abs(d.y) <= 0.5)) break;
            }
            if (i == n) return true;
        }
    }
    return false;
}

}  // namespace

// The general project reader skips optional values of the wrong type.
// A malformed minimum must not become an absent minimum in surface mode.
void SurfaceRouting::check_project(std::string_view project) const {
    JsonValue root;
    std::string error;
    if (!StrictJsonParser(project).parse(root, error))
        throw std::invalid_argument("--route-surface: Invalid project file. " + error);
    const auto member = [](const JsonValue& obj, const char* key) -> const JsonValue* {
        require(obj.kind == JsonValue::Kind::Object, "Invalid project settings.");
        const auto it = obj.obj_val.find(key);
        return it == obj.obj_val.end() ? nullptr : &it->second;
    };
    const auto minimum = [&](const JsonValue& obj, const char* key, double applied_um) {
        const auto* v = member(obj, key);
        if (v && (v->kind != JsonValue::Kind::Number || !(v->num_val >= 0) || !(v->num_val * 1000 <= applied_um)))
            throw std::invalid_argument(std::string("--route-surface: Cannot enforce project minimum ") + key + ".");
    };
    if (const auto* nets = member(root, "net_settings")) {
        if (const auto* classes = member(*nets, "classes")) {
            require(classes->kind == JsonValue::Kind::Array, "Invalid project net classes.");
            for (const auto& c : classes->arr_val) minimum(c, "clearance", air_);
        }
    }
    const JsonValue* rules = &root;
    for (const auto key : {"board", "design_settings", "rules"}) {
        rules = member(*rules, key);
        if (!rules) return;
    }
    minimum(*rules, "min_track_width", min_width_);
    minimum(*rules, "min_clearance", air_);
    minimum(*rules, "min_copper_edge_clearance", edge_);
    minimum(*rules, "min_groove_width", slot_);
}

SurfaceRouting::SurfaceRouting(const Board& board, const KiCadPcb& pcb, const InsulationSpec& spec,
                               const KiCadDesignRules& rules, std::string_view dru, RouterOptions& opt)
    : model_(build_board_surface_model(pcb)), pcb_(pcb), layers_(pcb.copper_layer_names()), vias_(board.vias), spec_(spec) {
    require(board.nets.size() >= 2 && layers_.size() >= 2 && layers_.front() == "F.Cu" &&
            layers_.back() == "B.Cu" && board.layers.size() == layers_.size() &&
            board.fixed_wires.empty() && board.fixed_vias.empty() && board.planes.empty() &&
            board.pins_not_found.empty() && pcb.segments.empty() && pcb.arcs.empty() && pcb.vias.empty() &&
            pcb.zones.empty() && spec.hardware.empty(), "Use matching copper layers on an empty board without hardware.");
    for (std::size_t i = 0; i < layers_.size(); ++i)
        require(board.layers[i].name == layers_[i], "The DSN and native copper layers differ.");
    require(!opt.allow_partial_vias, "Only through vias are supported.");
    for (const auto& via : vias_) {
        const auto span = effective_via_span(board, via);
        require(via.kind == ViaKind::Through && span.from == 0 && span.to == static_cast<int>(layers_.size()) - 1 &&
                via.backdrill_from < 0 && via.backdrill_to < 0, "Only through vias are supported.");
    }
    require(model_.valid && model_.outer_arcs.empty(), "The board surface needs a complete polygon outline.");
    require(board.boundaries.size() == 1 && same_ring(board.boundaries.front(), model_.outer_poly) &&
            board.cutouts.size() == model_.openings.size(), "The DSN and native board outlines or openings differ.");
    std::vector<bool> used(board.cutouts.size());
    for (const auto& op : model_.openings) {
        std::size_t i = 0;
        while (i < used.size() && (used[i] || !same_ring(board.cutouts[i].pts, op.poly))) ++i;
        require(i < used.size() && op.arcs.empty(), "The board needs matching polygon cutouts.");
        used[i] = true;
    }
    require(spec.domains.size() >= 2 && !spec.pairs.empty(), "Supply at least two domains and all pair records.");
    air_ = std::max(opt.min_clearance_um, rules.board_rules.min_clearance_um.value_or(0.0));
    double surface = std::numeric_limits<double>::infinity();
    slot_ = surface;
    for (const auto& pair : spec.pairs) {
        const auto& record = pair.record;
        require(record.min_clearance_mm && record.min_creepage_mm && record.min_slot_width_mm &&
                !record.reduced_clearance_mm && !record.reduced_creepage_mm,
                "Supply the full air distance, surface distance and minimum slot width.");
        require(layers_.size() == 2 || (record.min_inner_clearance_mm && *record.min_inner_clearance_mm > 0 &&
                                      std::isfinite(*record.min_inner_clearance_mm)),
                "Supply min_inner_clearance_mm on a multilayer board.");
        const double air = *record.min_clearance_mm * 1000;
        const double creep = *record.min_creepage_mm * 1000;
        const double slot = *record.min_slot_width_mm * 1000;
        require(std::isfinite(air + creep + slot) && air > 0 && creep > 0 && slot > 0,
                "Invalid insulation distances.");
        air_ = std::max(air_, air);
        surface = std::min(surface, creep);
        slot_ = std::min(slot_, slot);
    }
    edge_ = std::max(opt.edge_clearance_um, rules.board_rules.min_copper_edge_clearance_um.value_or(0.0));
    for (const auto& c : rules.net_classes) air_ = std::max(air_, c.clearance_um.value_or(0.0));
    min_width_ = rules.board_rules.min_track_width_um.value_or(0.0);
    require(std::isfinite(min_width_) && min_width_ >= 0, "Invalid project min_track_width.");
    for (const auto& n : board.nets) {
        air_ = std::max(air_, n.clearance);
        const double width = n.width > 0 ? n.width : board.default_width;
        require(width >= min_width_, "A DSN track width is below the project min_track_width.");
    }
    custom_minima(dru, air_, surface);
    const auto initial = audit_insulation(pcb, spec_);
    require(passes(initial), "The insulation audit failed or has no measured distance.");
    domains_.assign(board.nets.size(), spec.domains.size());
    for (std::size_t d = 0; d < initial.domains.size(); ++d) {
        for (const auto& name : initial.domains[d].nets) {
            const int n = board.net_index(name);
            require(n >= 0 && domains_[n] == spec.domains.size(), "Missing or ambiguous DSN net.");
            domains_[n] = d;
        }
    }
    std::vector<bool> has_pad(board.nets.size());
    std::vector<bool> seen(board.pads.size());
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const int net = board.net_index(pad.net_name);
            require(net >= 0 && pad.pad_type == "smd" && (pad.pad_shape == "circle" || pad.pad_shape == "rect") &&
                    pad.copper_layers.size() == 1 &&
                    (pad.copper_layers.front() == "F.Cu" || pad.copper_layers.front() == "B.Cu"),
                    "Use round or rectangular outer SMD pads.");
            const auto shape = pad.copper_shape_world();
            require(on_board(shape), "A pad touches an opening or the board edge.");
            bool matched = false;
            for (int i : board.nets[net].pads) {
                const auto& p = board.pads[i];
                if (seen[i] || p.copper.size() != 1 || p.copper.front().layer != board.layer_index(pad.copper_layers.front()) ||
                    p.ref != fp.reference || p.pin != pad.pad_number) continue;
                const auto& source = p.copper.front().shape;
                if (source.kind != shape.kind || !source.holes.empty()) continue;
                if (shape.kind == Shape::Kind::Polygon) {
                    if (!same_ring(source.pts, shape.pts)) continue;
                } else if (!(norm(native(source.a) - shape.a) <= 0.5 && std::abs(source.r - shape.r) <= 0.5)) {
                    continue;
                }
                seen[i] = matched = true;
                break;
            }
            require(matched, "The native pad and the DSN pad do not agree.");
            has_pad[net] = true;
        }
    }
    require(std::all_of(seen.begin(), seen.end(), [](bool v) { return v; }) &&
            std::all_of(has_pad.begin(), has_pad.end(), [](bool v) { return v; }) &&
            std::find(domains_.begin(), domains_.end(), spec.domains.size()) == domains_.end(),
            "Each net needs native copper and exactly one domain.");
    opt.min_clearance_um = air_;
    opt.edge_clearance_um = edge_;
    // Read the current route and repair overlay only in serial search.
    opt.threads = 1;
    opt.batch_size = 1;
    opt.wide_batch = false;
    opt.escape_planner = false;
    opt.cleanup = false;
    opt.surface_routing = this;
}

bool SurfaceRouting::passes(const InsulationReport& report) const {
    const auto count = spec_.domains.size();
    if (report.pairs.size() != count * (count - 1) / 2) return false;
    for (const auto& pair : report.pairs) {
        // The audit can prove a lower bound without measuring a surface path.
        // Routing requires the actual path, including any opposite-face wrap.
        if (pair.result != InsulationResult::Pass || !pair.surface_distance_mm ||
            !std::isfinite(*pair.surface_distance_mm) || !(pair.lower_bound_mm.value_or(-1) >= air_ / 1000))
            return false;
    }
    return true;
}

bool SurfaceRouting::on_board(const Shape& shape) const {
    const auto& outer = model_.outer_poly;
    if (shape.bbox().empty() || !point_in_polygon(shape.kind == Shape::Kind::Polygon ? shape.pts.front() : shape.a,
                                                  outer)) return false;
    // Include the full track width along each edge. A narrow slot still removes board material.
    for (std::size_t i = 0; i < outer.size(); ++i)
        if (dist_segment_shape(outer[i], outer[(i + 1) % outer.size()], shape) <= edge_) return false;
    for (const auto& op : model_.openings)
        if (dist_shape_shape(shape, opening_to_shape(op)) <= edge_) return false;
    return true;
}

bool SurfaceRouting::check_copper(const std::vector<NetRoute>& live, int net, const NetRoute* candidate) {
    if (live.size() != domains_.size()) return false;
    RoutedDomains extra(spec_.domains.size());
    const auto append = [&](std::size_t n, const NetRoute& route, bool proposed) {
        if (!route.arcs.empty()) return false;
        auto& items = extra[domains_[n]];
        const auto add = [&](Shape shape, int first, int last) {
            if (proposed) ++queries;
            if (!on_board(shape)) return false;
            SurfaceCopper item;
            item.box = shape.bbox();
            item.shape = std::move(shape);
            item.front = first == 0;
            item.back = last == static_cast<int>(layers_.size()) - 1;
            for (int l = first + item.front; l <= last - item.back; ++l)
                item.inner_layers.push_back(layers_[l]);
            items.push_back(std::move(item));
            return true;
        };
        for (const auto& w : route.wires) {
            if (w.layer < 0 || static_cast<std::size_t>(w.layer) >= layers_.size() ||
                !(w.width > 0) || !std::isfinite(w.width) || w.width < min_width_ || w.pts.size() < 2)
                return false;
            for (std::size_t k = 1; k < w.pts.size(); ++k) {
                const Vec2 a = native(w.pts[k - 1]), b = native(w.pts[k]);
                if (!std::isfinite(norm(b - a)) || !add(Shape::capsule(a, b, w.width / 2), w.layer, w.layer))
                    return false;
            }
        }
        for (const auto& via : route.vias) {
            if (via.padstack < 0 || static_cast<std::size_t>(via.padstack) >= vias_.size()) return false;
            const auto& ps = vias_[via.padstack];
            if (!(ps.drill > 0 && ps.diameter > ps.drill) || !std::isfinite(ps.diameter + norm(via.pos)) ||
                !add(Shape::circle(native(via.pos), ps.diameter / 2), 0, static_cast<int>(layers_.size()) - 1))
                return false;
        }
        return true;
    };
    for (std::size_t n = 0; n < live.size(); ++n)
        if (!append(n, live[n], !candidate)) return false;
    if (candidate && (net < 0 || static_cast<std::size_t>(net) >= live.size() || !append(net, *candidate, true)))
        return false;
    // One minimum over the union checks every segment and via, including interactions
    // between different runs of this same path. Do not ignore intermediate copper.
    return passes(audit_routed_insulation(pcb_, spec_, extra));
}

bool SurfaceRouting::accepts(int net, const NetRoute& candidate, const std::vector<NetRoute>& live) {
    const bool ok = check_copper(live, net, &candidate);
    if (!ok) ++rejections;
    return ok;
}

void SurfaceRouting::check_output(const Board& board, const RouterOptions& opt, const RouteResult& result,
                                  std::string_view session, const KiCadPcb& written) {
    const auto ses = read_ses(session);
    RouteResult rounded;
    rounded.nets.resize(board.nets.size());
    for (const auto& w : ses.wires) {
        const int net = board.net_index(w.net), layer = board.layer_index(w.layer);
        require(net >= 0 && layer >= 0, "Unknown session copper.");
        rounded.nets[net].wires.push_back({layer, w.width_um, w.pts});
    }
    for (const auto& v : ses.vias) {
        const int net = board.net_index(v.net);
        const auto named = [&](const auto& ps) { return ps.name == v.padstack; };
        const auto ps = std::find_if(vias_.begin(), vias_.end(), named);
        const auto def = std::find_if(ses.padstacks.begin(), ses.padstacks.end(), named);
        require(net >= 0 && ps != vias_.end() && def != ses.padstacks.end() &&
                std::count_if(ses.padstacks.begin(), ses.padstacks.end(), named) == 1 &&
                def->unsupported_reason.empty() && def->layers == layers_ &&
                std::abs(def->diameter_um - ps->diameter) < 1e-6 && std::abs(def->drill_um - ps->drill) < 1e-6,
                "Unknown or changed session via.");
        rounded.nets[net].vias.push_back({static_cast<int>(ps - vias_.begin()), v.pos});
    }
    const std::array<const RouteResult*, 2> routes{&result, &rounded};
    for (const auto* route : routes) {
        require(check_copper(route->nets, -1, nullptr), "The final copper failed the surface check.");
        require(verify_routes(board, *route, opt).empty(), "The exact clearance check failed.");
    }
    require(written.arcs.empty() && written.copper_layer_names() == layers_, "Unexpected native copper.");
    RouteResult native_route;
    native_route.nets.resize(board.nets.size());
    for (const auto& s : written.segments) {
        const int net = board.net_index(s.net_name), layer = board.layer_index(s.layer);
        require(s.width_um >= min_width_, "A native track is below the project min_track_width.");
        require(net >= 0 && layer >= 0, "Unknown native track.");
        native_route.nets[net].wires.push_back({layer, s.width_um, {native(s.start_um), native(s.end_um)}});
    }
    for (const auto& v : written.vias) {
        const int net = board.net_index(v.net_name);
        const auto ps = std::find_if(vias_.begin(), vias_.end(), [&](const auto& pad) {
            return std::abs(pad.diameter - v.size_um) < 1e-6 && std::abs(pad.drill - v.drill_um) < 1e-6;
        });
        require(net >= 0 && ps != vias_.end() && v.via_type == "through" && v.span_layers == layers_ &&
                v.padstack_raw.empty() && v.backdrill_start_layer.empty(), "Unknown or changed native via.");
        native_route.nets[net].vias.push_back({static_cast<int>(ps - vias_.begin()), native(v.position_um)});
    }
    require(check_copper(native_route.nets, -1, nullptr) && verify_routes(board, native_route, opt).empty() &&
            passes(audit_insulation(written, spec_)), "The native copper failed verification.");
}
}  // namespace kr::detail
