// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_contract.hpp"
#include "board_shapes.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>

#include "kr/board_input.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {
namespace {

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

std::string number(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("em.dimension_invalid");
    if (value == 0.0) value = 0.0;  // Use one representation for both signs of zero.
    char buf[64];
    auto result = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general);
    return {buf, result.ptr};
}

std::string nm(double um) {
    const double value = um * 1000;
    if (!std::isfinite(value) || std::abs(value) > 9007199254740991.0)
        throw std::invalid_argument("em.dimension_invalid");
    return std::to_string(std::llround(value));
}

std::string point(Vec2 p) {
    return "[" + nm(p.x) + "," + nm(p.y) + "]";
}

std::string box_json(Box b) {
    return "[" + nm(b.x0) + "," + nm(b.y0) + "," + nm(b.x1) + "," + nm(b.y1) + "]";
}

template<class Range, class Format>
std::string array(const Range& items, Format format) {
    std::string out = "[";
    for (const auto& item : items) {
        if (out.size() > 1) out += ',';
        out += format(item);
    }
    out += ']';
    return out;
}

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

std::string stackup_json(const KiCadPcb& board) {
    const auto& stack = board.stackup;
    const auto layers = board.copper_layer_names();
    if (!stack.missing_fields.empty() || layers.size() < 2 || layers.size() != stack.copper_layers.size())
        throw std::invalid_argument("em.stackup_missing");
    std::vector<std::string> plies;
    std::size_t next = 0;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto& copper = stack.copper_layers[i];
        if (copper.canonical_name != layers[i] || copper.thickness_um.value_or(0) < 0.001)
            throw std::invalid_argument("em.stackup_missing");
        plies.push_back("{\"copper\":" + quote(layers[i]) + ",\"thickness_nm\":" + nm(*copper.thickness_um) + "}");
        while (next < stack.dielectrics.size() && stack.dielectrics[next].upper_copper_layer == layers[i]) {
            const auto& d = stack.dielectrics[next++];
            if (d.lower_copper_layer.empty() || d.thickness_um.value_or(0) < 0.001 ||
                d.epsilon_r.value_or(0) < 1 || d.loss_tangent.value_or(-1) < 0)
                throw std::invalid_argument("em.stackup_missing");
            plies.push_back("{\"dielectric\":" + quote(d.name) + ",\"material\":" + quote(d.material) +
                            ",\"height_nm\":" + nm(*d.thickness_um) + ",\"dk\":" + number(*d.epsilon_r) +
                            ",\"df\":" + number(*d.loss_tangent) + "}");
        }
    }
    if (next != stack.dielectrics.size()) throw std::invalid_argument("em.stackup_missing");
    return array(plies, [](const auto& ply) -> const auto& { return ply; });
}

std::string pad_ref(const Em3dPadRef& pad) {
    return "{\"ref\":" + quote(pad.reference) + ",\"number\":" + quote(pad.number) + "}";
}

Box region(const KiCadPcb& board, const Em3dCutout& request) {
    const bool select_pads = !request.pads.empty();
    if (request.box_um.has_value() == select_pads || !(request.margin_um >= 0) ||
        !(request.boundary_padding_um >= 0))
        throw std::invalid_argument("em.region_invalid");
    // The request hash must distinguish all dimensions that can change the cut.
    auto on_grid = [](double um) {
        if (std::round(um * 1000) / 1000 != um) throw std::invalid_argument("em.dimension_invalid");
    };
    on_grid(request.margin_um);
    on_grid(request.boundary_padding_um);
    if (request.plating_um) on_grid(*request.plating_um);
    Box box = request.box_um.value_or(Box{});
    if (request.box_um) {
        for (double value : {box.x0, box.y0, box.x1, box.y1}) on_grid(value);
    }
    for (const auto& selected : request.pads) {
        bool found = false;
        for (const auto& fp : board.footprints) {
            if (fp.reference != selected.reference || blank(fp.reference)) continue;
            for (const auto& pad : fp.pads) {
                if (!selected.number.empty() && pad.pad_number != selected.number) continue;
                box.add(pad.copper_shape_world().bbox());
                found = true;
            }
        }
        if (!found) throw std::invalid_argument("em.pad_missing");
    }
    if (!(box.x0 < box.x1 && box.y0 < box.y1)) throw std::invalid_argument("em.region_invalid");
    // Extend a rotated pad to the next nanometer. Ignore arithmetic errors at grid points.
    box = box.inflated(request.margin_um);
    auto upper = [](double um) { return std::ceil((um - kZeroGap) * 1000) / 1000; };
    box = {-upper(-box.x0), -upper(-box.y0), upper(box.x1), upper(box.y1)};
    if (!(box.x0 < box.x1 && box.y0 < box.y1)) throw std::invalid_argument("em.region_invalid");
    return box;
}

std::string ports_json(const KiCadPcb& board, const Em3dCutout& request, Box box) {
    auto terminal = [&](const Em3dTerminal& t, const char* error) {
        if (t.position_um) {
            const auto p = *t.position_um;
            if (!box.contains(p) || blank(t.net) || !board.stackup.find_copper(t.layer) ||
                std::abs(p.x * 1000 - std::round(p.x * 1000)) > kZeroGap ||
                std::abs(p.y * 1000 - std::round(p.y * 1000)) > kZeroGap)
                throw std::invalid_argument(error);
            bool contact = false;
            std::string pad_field;
            if (t.pad.reference.empty() && t.pad.number.empty()) {
                for (const auto* fill : board.filled_polygons_on_layer(t.layer, t.net))
                    if (!fill->is_island && point_in_polygon(p, fill->pts_um)) contact = true;
            } else {
                for (const auto& fp : board.footprints) {
                    if (fp.reference != t.pad.reference) continue;
                    const auto pads = board.root.items.at(fp.top_level_index).find_all("pad");
                    for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                        const auto& pad = fp.pads[i];
                        if (pad.pad_number != t.pad.number || pad.net_name != t.net ||
                            !pad.on_layer(t.layer) || pad.pad_type != "smd") continue;
                        if (!pad_field.empty()) throw std::invalid_argument(error);
                        pad_field = "\"pad\":" + pad_ref(t.pad) + ",";
                        for (const auto& part : detail::checked_pad_copper(pad, pads.at(i)))
                            if (dist_point_shape(p, part) <= kZeroGap) contact = true;
                    }
                }
            }
            if (!contact) throw std::invalid_argument(error);
            return "{" + pad_field + "\"at\":" + point(p) + ",\"layer\":" + quote(t.layer) +
                   ",\"net\":" + quote(t.net) + "}";
        }
        if (blank(t.net) || blank(t.pad.reference) || blank(t.pad.number) || blank(t.layer))
            throw std::invalid_argument(error);
        const KiCadPad* match = nullptr;
        for (const auto& fp : board.footprints) {
            if (fp.reference != t.pad.reference) continue;
            for (const auto& pad : fp.pads) {
                if (pad.pad_number != t.pad.number || pad.net_name != t.net || !pad.on_layer(t.layer)) continue;
                const auto bounds = pad.copper_shape_world().bbox();
                const Vec2 center{(bounds.x0 + bounds.x1) / 2, (bounds.y0 + bounds.y1) / 2};
                if (match || !box.contains(center) || pad.pad_type == "np_thru_hole")
                    throw std::invalid_argument(error);
                match = &pad;
            }
        }
        if (!match) throw std::invalid_argument(error);
        return "{\"pad\":" + pad_ref(t.pad) + ",\"layer\":" + quote(t.layer) + ",\"net\":" + quote(t.net) + "}";
    };
    if (request.ports.empty()) throw std::invalid_argument("em.port_missing");
    std::set<std::string> names;
    return array(request.ports, [&](const Em3dPort& p) {
        if (blank(p.name) || !names.insert(p.name).second) throw std::invalid_argument("em.port_invalid");
        if (p.signal.net == p.return_conductor.net) throw std::invalid_argument("em.port_return_missing");
        const auto ref = terminal(p.return_conductor, "em.port_return_missing");
        return "{\"name\":" + quote(p.name) + ",\"signal\":" + terminal(p.signal, "em.port_signal_missing") +
               ",\"return\":" + ref + "}";
    });
}

// Each index selects a whole primitive. The two sets use opposite sides of the same clip box.
struct Manifest {
    std::vector<std::string> geometry;
    std::vector<std::size_t> included, excluded;
    std::set<std::string> excluded_nets;

    void add(std::string_view kind, std::string_view net, std::string_view uuid,
             bool intersects, bool contained, const std::string& fields) {
        if (intersects) included.push_back(geometry.size());
        if (!contained) {
            excluded.push_back(geometry.size());
            if (!net.empty()) excluded_nets.emplace(net);
        }
        geometry.push_back("{\"kind\":" + quote(kind) + ",\"net\":" + quote(net) +
                           ",\"uuid\":" + quote(uuid) + "," + fields + "}");
    }
};

bool inside(Box box, Box bounds) {
    return box.contains({bounds.x0, bounds.y0}) && box.contains({bounds.x1, bounds.y1});
}

void tracks(Manifest& out, const KiCadPcb& board, Box box, const Shape& clip) {
    auto fields = [&](const KiCadSegment& s) {
        const auto& node = board.root.items.at(s.top_level_index);
        const auto* start = node.find("start");
        const auto* end = node.find("end");
        if (s.width_um <= 0 || !board.stackup.find_copper(s.layer) ||
            !start || start->size() < 3 || !end || end->size() < 3)
            throw std::invalid_argument("em.track_invalid");
        return "\"layer\":" + quote(s.layer) + ",\"start\":" + point(s.start_um) +
               ",\"end\":" + point(s.end_um) + ",\"width_nm\":" + nm(s.width_um);
    };
    for (const auto& s : board.segments) {
        const auto shape = Shape::capsule(s.start_um, s.end_um, s.width_um / 2);
        out.add("segment", s.net_name, s.uuid, dist_shape_shape(shape, clip) <= kZeroGap,
                inside(box, shape.bbox()), fields(s));
    }
    for (const auto& arc : board.arcs) {
        const double radius = arc.width_um / 2;
        bool contained = box.contains(arc.start_um);
        for (std::size_t i = 0; i < clip.pts.size() && contained; ++i) {
            std::vector<double> cuts;
            const auto gap = arc.edge_intersections(clip.pts[i], clip.pts[(i + 1) % clip.pts.size()], cuts);
            contained = gap + kZeroGap >= radius;
        }
        out.add("arc", arc.net_name, arc.uuid, arc.distance_to_shape_um(clip) <= radius + kZeroGap,
                contained, fields(arc) + ",\"mid\":" + point(arc.mid_um));
    }
}

// Check the layer names before the stackup lookup. A missing copper layer is still copper.
bool declares_copper(const KiCadSExpr& node) {
    for (const auto& field : node.items) {
        if (field.head() != "layer" && field.head() != "layers") continue;
        for (std::size_t i = 1; i < field.size(); ++i)
            if (field.items[i].atom.ends_with(".Cu")) return true;
    }
    return false;
}

void check_graphics(const KiCadSExpr& parent, std::string_view prefix) {
    for (const auto& item : parent.items)
        if (item.head().starts_with(prefix) && declares_copper(item))
            throw std::invalid_argument("em.graphic_unsupported");
}

bool copper_zone(const KiCadSExpr& node) {
    if (declares_copper(node)) return true;
    for (const auto& field : node.items)
        if (field.head() == "filled_polygon" && declares_copper(field))
            throw std::invalid_argument("em.zone_unsupported");
    return false;
}

void holes_and_pads(Manifest& out, const KiCadPcb& board, Box box, const Shape& clip,
                    std::optional<double> plating) {
    for (const auto& v : board.vias) {
        if (!plating) throw std::invalid_argument("em.plating_missing");
        const auto& node = board.root.items.at(v.top_level_index);
        const auto* at = node.find("at");
        if (!(v.size_um > v.drill_um && v.drill_um > 0) || v.span_layers.size() < 2 ||
            !board.stackup.find_copper(v.start_layer) || !board.stackup.find_copper(v.end_layer) ||
            !at || at->size() < 3)
            throw std::invalid_argument("em.via_invalid");
        if (!v.padstack_raw.empty() || v.remove_unused_layers || node.find("backdrill"))
            throw std::invalid_argument("em.via_unsupported");
        const auto shape = Shape::circle(v.position_um, v.size_um / 2);
        out.add("via", v.net_name, v.uuid, dist_shape_shape(shape, clip) <= kZeroGap, inside(box, shape.bbox()),
                "\"type\":" + quote(v.via_type) + ",\"at\":" + point(v.position_um) + ",\"diameter_nm\":" + nm(v.size_um) +
                ",\"drill_nm\":" + nm(v.drill_um) + ",\"layers\":" + array(v.span_layers, quote));
    }
    for (const auto& fp : board.footprints) {
        const auto& node = board.root.items.at(fp.top_level_index);
        check_graphics(node, "fp_");
        for (const auto* zone : node.find_all("zone"))
            if (!zone->find("keepout") && copper_zone(*zone)) throw std::invalid_argument("em.zone_unsupported");
        const auto pads = node.find_all("pad");
        if (pads.size() != fp.pads.size()) throw std::invalid_argument("em.pad_invalid");
        for (std::size_t i = 0; i < pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            const auto* remove = pads[i]->find("remove_unused_layers");
            if (pads[i]->find("padstack") || pads[i]->find("chamfer") ||
                (remove && remove->size() > 1 && remove->atom_at(1) == "yes"))
                throw std::invalid_argument("em.pad_unsupported");
            const bool plated = pad.pad_type == "thru_hole";
            if (plated && !plating) throw std::invalid_argument("em.plating_missing");
            if (!pad.has_layer_list) throw std::invalid_argument("em.pad_invalid");
            if (pad.copper_layers.empty() && pad.drill_um == 0) continue;
            for (const auto& layer : pad.copper_layers)
                if (!board.stackup.find_copper(layer)) throw std::invalid_argument("em.pad_invalid");
            if (pad.size_um.x <= 0 || pad.size_um.y <= 0 || (plated && pad.drill_um <= 0))
                throw std::invalid_argument("em.pad_invalid");
            std::vector<Shape> parts;
            std::string polygons;
            const auto& shape = pad.pad_shape;
            if (shape == "roundrect" && pad.roundrect_rratio && *pad.roundrect_rratio <= 0.5) {
                const auto bounds = pad.copper_shape_world().bbox();
                const Vec2 center{(bounds.x0 + bounds.x1) / 2, (bounds.y0 + bounds.y1) / 2};
                append_rounded_rect_shapes(center, pad.size_um, *pad.roundrect_rratio *
                                           std::min(pad.size_um.x, pad.size_um.y), pad.rotation_deg, parts);
            } else if (shape == "circle" || shape == "oval" || shape == "rect") {
                parts.push_back(pad.copper_shape_world());
            } else if (shape == "custom" && pad.pad_type == "smd") {
                parts = detail::checked_pad_copper(pad, pads[i]);
                const auto* primitives = pads[i]->find("primitives");
                if (!primitives || parts.size() < 2 || parts.size() != primitives->size() ||
                    parts.front().kind != Shape::Kind::Circle)
                    throw std::invalid_argument("em.pad_unsupported");
                polygons = ",\"anchor\":\"circle\",\"polygons\":[";
                for (std::size_t k = 1; k < parts.size(); ++k) {
                    if (parts[k].kind != Shape::Kind::Polygon || primitives->items[k].head() != "gr_poly")
                        throw std::invalid_argument("em.pad_unsupported");
                    if (k > 1) polygons += ',';
                    polygons += array(parts[k].pts, point);
                }
                polygons += ']';
            } else {
                throw std::invalid_argument("em.pad_unsupported");
            }
            if (const auto hole = pad.hole_shape_world()) parts.push_back(*hole);
            bool intersects = false, contained = true;
            for (const auto& part : parts) {
                intersects |= dist_shape_shape(part, clip) <= kZeroGap;
                contained &= inside(box, part.bbox());
            }
            out.add("pad", pad.net_name, pad.uuid, intersects, contained,
                    "\"pad\":" + pad_ref({fp.reference, pad.pad_number}) + ",\"type\":" + quote(pad.pad_type) +
                    ",\"shape\":" + quote(shape) + ",\"at\":" + point(pad.position_um) +
                    ",\"size\":" + point(pad.size_um) + ",\"rotation_deg\":" + number(pad.rotation_deg) +
                    ",\"corner_ratio\":" + number(pad.roundrect_rratio.value_or(0)) +
                    ",\"drill\":" + point(pad.drill_size_um) + ",\"offset\":" + point(pad.drill_offset_um) +
                    ",\"layers\":" + array(pad.copper_layers, quote) + polygons);
        }
    }
}

// The native reader uses chords for some checks. Keep each original arc in the contract.
std::string ring(const KiCadSExpr& polygon) {
    auto xy = [](const KiCadSExpr* p) {
        if (!p || p->size() != 3) throw std::invalid_argument("em.zone_invalid");
        return point({p->number_at(1) * 1000, p->number_at(2) * 1000});
    };
    const auto* pts = polygon.find("pts");
    if (!pts || pts->size() < 2) throw std::invalid_argument("em.zone_invalid");
    std::string result = "[";
    for (std::size_t i = 1; i < pts->size(); ++i) {
        if (i > 1) result += ',';
        const auto& p = pts->items[i];
        if (p.head() == "xy") result += xy(&p);
        else if (p.head() == "arc")
            result += "{\"start\":" + xy(p.find("start")) + ",\"mid\":" + xy(p.find("mid")) +
                      ",\"end\":" + xy(p.find("end")) + "}";
        else throw std::invalid_argument("em.zone_unsupported");
    }
    result += ']';
    return result;
}

void zones(Manifest& out, const KiCadPcb& board, Box box, const Shape& clip) {
    for (const auto& z : board.zones) {
        if (z.is_keepout) continue;
        const auto& node = board.root.items.at(z.top_level_index);
        if (!copper_zone(node)) continue;
        for (const auto& layer : z.layers)
            if (layer.ends_with(".Cu") && !board.stackup.find_copper(layer))
                throw std::invalid_argument("em.zone_unsupported");
        const auto polygons = node.find_all("polygon");
        const auto fills = node.find_all("filled_polygon");
        if (polygons.empty() || fills.empty() || fills.size() != z.filled_polygons.size())
            throw std::invalid_argument("em.zone_invalid");
        std::string cutouts = "[";
        for (std::size_t i = 1; i < polygons.size(); ++i) {
            if (i > 1) cutouts += ',';
            cutouts += ring(*polygons[i]);
        }
        cutouts += ']';
        bool intersects = false, contained = true;
        for (std::size_t i = 0; i < fills.size(); ++i) {
            const auto& fill = z.filled_polygons[i];
            const auto* pts = fills[i]->find("pts");
            if (!pts || pts->size() != fill.pts_um.size() + 1 || !board.stackup.find_copper(fill.layer) ||
                (z.layers.size() > 1 && !fills[i]->find("layer")))
                throw std::invalid_argument("em.zone_unsupported");
            intersects |= dist_shape_shape(Shape::polygon(fill.pts_um), clip) <= kZeroGap;
            contained &= inside(box, fill.bbox_um);
        }
        out.add("zone", z.net_name, z.uuid, intersects, contained,
                "\"outline\":" + ring(*polygons.front()) + ",\"cutouts\":" + cutouts +
                ",\"fills\":" + array(z.filled_polygons, [](const KiCadFilledPolygon& f) {
                    return "{\"layer\":" + quote(f.layer) + ",\"island\":" + (f.is_island ? "true" : "false") +
                           ",\"points\":" + array(f.pts_um, point) + "}";
                }));
    }
}

}  // namespace

std::string export_em3d_cutout(std::string_view kicad_pcb, const Em3dCutout& request) {
    const auto board = read_kicad_pcb(kicad_pcb);
    const auto stackup = stackup_json(board);
    const auto box = region(board, request);
    const auto ports = ports_json(board, request, box);
    if (request.plating_um && !(*request.plating_um >= 0.001)) throw std::invalid_argument("em.plating_missing");
    const auto options = "{\"box_nm\":" + (request.box_um ? box_json(*request.box_um) : std::string("null")) +
                         ",\"pads\":" + array(request.pads, pad_ref) + ",\"margin_nm\":" + nm(request.margin_um) +
                         ",\"boundary_padding_nm\":" + nm(request.boundary_padding_um) +
                         ",\"plating_nm\":" + (request.plating_um ? nm(*request.plating_um) : "null") +
                         ",\"ports\":" + ports + "}";
    const auto clip = Shape::rect(box.x0, box.y0, box.x1, box.y1);
    Manifest out;
    check_graphics(board.root, "gr_");
    tracks(out, board, box, clip);
    holes_and_pads(out, board, box, clip, request.plating_um);
    zones(out, board, box, clip);
    auto index = [](std::size_t i) { return std::to_string(i); };
    return "{\"schema\":\"kr.em3d.cutout\",\"schema_version\":1,\"units\":\"nm\",\"y_axis\":\"down\","
           "\"board_sha256\":" + quote(input_sha256(kicad_pcb)) +
           ",\"request_sha256\":" + quote(input_sha256(options)) + ",\"request\":" + options +
           ",\"clip_nm\":" + box_json(box) + ",\"stackup\":" + stackup +
           ",\"geometry\":" + array(out.geometry, [](const auto& item) -> const auto& { return item; }) +
           ",\"included\":" + array(out.included, index) + ",\"excluded\":" + array(out.excluded, index) +
           ",\"excluded_nets\":" + array(out.excluded_nets, quote) + "}\n";
}

}  // namespace kr
