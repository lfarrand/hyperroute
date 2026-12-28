// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "router_surface.hpp"

#include <cmath>
#include <stdexcept>

#include "kr/ses_reader.hpp"
#include "strict_json.hpp"

namespace kr::detail {
namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(std::string("--route-surface: ") + reason);
}

// The DSN harness can omit only a creepage proxy. Apply every minimum to the
// sole pair, even when a layer or condition would restrict the original rule.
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

SurfaceCopper front(Shape shape) {
    SurfaceCopper item;
    item.box = shape.bbox();
    item.shape = std::move(shape);
    item.front = true;
    return item;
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

template<class Visit>
bool segments(const NetRoute& route, double min_width, Visit visit) {
    if (!route.vias.empty() || !route.arcs.empty()) return false;
    for (const auto& w : route.wires) {
        if (w.layer != 0 || !(w.width > 0) || !std::isfinite(w.width) || w.width < min_width || w.pts.size() < 2)
            return false;
        for (std::size_t k = 1; k < w.pts.size(); ++k) {
            const Vec2 a = native(w.pts[k - 1]), b = native(w.pts[k]);
            if (!std::isfinite(norm(b - a)) || !visit(Shape::capsule(a, b, w.width / 2))) return false;
        }
    }
    return true;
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
    : model_(build_board_surface_model(pcb)), spec_(spec) {
    require(board.nets.size() == 2 && board.layers.size() == 2 && board.layers[0].name == "F.Cu" &&
            board.layers[1].name == "B.Cu" && pcb.copper_layer_names() == std::vector<std::string>{"F.Cu", "B.Cu"} &&
            board.fixed_wires.empty() && board.fixed_vias.empty() && board.planes.empty() &&
            board.pins_not_found.empty() && pcb.segments.empty() && pcb.arcs.empty() && pcb.vias.empty() &&
            pcb.zones.empty() && spec.hardware.empty(), "Use two nets on an empty two-layer board without hardware.");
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
    require(spec.domains.size() == 2 && spec.pairs.size() == 1, "Supply two domains and one pair record.");
    const auto& record = spec.pairs.front().record;
    require(record.min_clearance_mm && record.min_creepage_mm && record.min_slot_width_mm &&
            !record.reduced_clearance_mm && !record.reduced_creepage_mm,
            "Supply the full air distance, surface distance and minimum slot width.");
    air_ = std::max({*record.min_clearance_mm * 1000, opt.min_clearance_um,
                     rules.board_rules.min_clearance_um.value_or(0.0)});
    surface_ = *record.min_creepage_mm * 1000;
    slot_ = *record.min_slot_width_mm * 1000;
    edge_ = std::max(opt.edge_clearance_um, rules.board_rules.min_copper_edge_clearance_um.value_or(0.0));
    for (const auto& c : rules.net_classes) air_ = std::max(air_, c.clearance_um.value_or(0.0));
    min_width_ = rules.board_rules.min_track_width_um.value_or(0.0);
    require(std::isfinite(min_width_) && min_width_ >= 0, "Invalid project min_track_width.");
    for (const auto& n : board.nets) {
        air_ = std::max(air_, n.clearance);
        const double width = n.width > 0 ? n.width : board.default_width;
        require(width >= min_width_, "A DSN track width is below the project min_track_width.");
    }
    custom_minima(dru, air_, surface_);
    require(std::isfinite(air_ + surface_ + slot_) && air_ > 0 && surface_ > 0 && slot_ > 0,
            "Invalid insulation distances.");
    check_board(pcb);

    std::vector<bool> seen(board.pads.size());
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const int net = board.net_index(pad.net_name);
            require(net >= 0 && pad.pad_type == "smd" && (pad.pad_shape == "circle" || pad.pad_shape == "rect") &&
                    pad.copper_layers == std::vector<std::string>{"F.Cu"}, "Use round or rectangular front SMD pads.");
            const auto shape = pad.copper_shape_world();
            require(on_board(shape), "A pad touches an opening or the board edge.");
            bool matched = false;
            for (int i : board.nets[net].pads) {
                const auto& p = board.pads[i];
                if (seen[i] || p.copper.size() != 1 || p.copper.front().layer != 0 ||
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
            pads_[net].push_back(front(shape));
        }
    }
    require(std::all_of(seen.begin(), seen.end(), [](bool v) { return v; }) &&
            !pads_[0].empty() && !pads_[1].empty(), "Missing native copper.");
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

void SurfaceRouting::check_board(const KiCadPcb& pcb) const {
    const auto report = audit_insulation(pcb, spec_);
    require(report.pairs.size() == 1 && report.domains[0].nets.size() == 1 && report.domains[1].nets.size() == 1 &&
            report.pairs.front().result == InsulationResult::Pass &&
            report.pairs.front().air_distance_mm.value_or(-1) >= air_ / 1000 &&
            report.pairs.front().surface_distance_mm.value_or(-1) >= surface_ / 1000,
            "The insulation audit failed or has no measured distance.");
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

bool SurfaceRouting::accepts(int net, const NetRoute& candidate, const NetRoute& other) {
    auto opposite = pads_[1 - net];
    const bool ok = segments(other, min_width_, [&](const Shape& shape) {
        opposite.push_back(front(shape));
        return true;
    }) && segments(candidate, min_width_, [&](const Shape& shape) {
        ++queries;
        const std::vector<SurfaceCopper> track{front(shape)};
        if (!on_board(shape) || !(shortest_outer_air_gap(track, opposite).um >= air_)) return false;
        const auto path = shortest_surface_path(model_, track, opposite, slot_);
        return path.covered && path.distance_um && std::isfinite(*path.distance_um) && *path.distance_um >= surface_;
    });
    if (!ok) ++rejections;
    return ok;
}

void SurfaceRouting::check_output(const Board& board, const RouterOptions& opt, const RouteResult& result,
                                  std::string_view session, const KiCadPcb& written) {
    const auto ses = read_ses(session);
    require(ses.vias.empty(), "The session has vias.");
    RouteResult rounded;
    rounded.nets.resize(2);
    for (const auto& w : ses.wires) {
        const auto net = board.net_index(w.net);
        require(net >= 0 && w.layer == "F.Cu", "Unknown session copper.");
        rounded.nets[net].wires.push_back({0, w.width_um, w.pts});
    }
    const std::array<const RouteResult*, 2> routes{&result, &rounded};
    for (const auto* route : routes) {
        require(route->nets.size() == 2 && verify_routes(board, *route, opt).empty(),
                "The exact clearance check failed.");
        for (int n = 0; n < 2; ++n)
            require(accepts(n, route->nets[n], route->nets[1 - n]), "The final copper failed the surface check.");
    }
    require(written.arcs.empty() && written.vias.empty(), "Unexpected native copper.");
    for (const auto& s : written.segments) {
        require(s.width_um >= min_width_, "A native track is below the project min_track_width.");
        require(s.layer == "F.Cu" && board.net_index(s.net_name) >= 0 && s.width_um > 0 &&
                on_board(Shape::capsule(s.start_um, s.end_um, s.width_um / 2)),
                "The native track is outside the checked surface.");
    }
    check_board(written);
}
}  // namespace kr::detail
