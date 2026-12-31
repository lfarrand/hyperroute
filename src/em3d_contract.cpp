// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_contract.hpp"
#include "board_shapes.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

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

std::int64_t nm_value(double um) {
    const double value = um * 1000;
    if (!std::isfinite(value) || std::abs(value) > 9007199254740991.0)
        throw std::invalid_argument("em.dimension_invalid");
    return std::llround(value);
}

std::string nm(double um) {
    return std::to_string(nm_value(um));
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

// Use the integer records from the v1 exporter. Do not convert board coordinates a second time.
using namespace layered;
using Record = detail::JsonValue;
Record decode(const std::string& bytes) {
    Record value;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(value, error)) throw std::invalid_argument("em.mesh_record");
    return value;
}

XY pair_nm(const Record& value) {
    const auto& a = value.arr_val;
    if (a.size() != 2 || !a[0].is_int || !a[1].is_int) throw std::invalid_argument("em.mesh_polygon");
    return {a[0].int_val, a[1].int_val};
}

Nm half(Nm width) {
    if (width % 2) throw std::invalid_argument("em.mesh_off_grid");
    return width / 2;
}

Polygon pad_polygon(XY c, XY size, Nm r) {
    auto x = half(size[0]), y = half(size[1]);
    if (!r) return rectangle(c[0] - x, c[1] - y, c[0] + x, c[1] + y);
    if (r < 0 || r > std::min(x, y)) throw std::invalid_argument("em.mesh_radius");
    auto poly = octagon(c, r);
    for (auto& p : poly) {
        p[0] += (p[0] < c[0] ? -1 : 1) * (x - r);
        p[1] += (p[1] < c[1] ? -1 : 1) * (y - r);
    }
    return poly;
}

// KiCad joins the outer ring to each hole with a doubled bridge.
std::vector<Polygon> fill_rings(const Record& points) {
    std::vector<Polygon> rings;
    Polygon path, loop;
    for (const auto& point : points.arr_val) loop.push_back(pair_nm(point));
    if (loop.size() < 3) throw std::invalid_argument("em.mesh_polygon");
    loop.push_back(loop.front());
    for (auto q : loop) {
        auto it = std::find(path.begin(), path.end(), q);
        if (it == path.end()) {
            path.push_back(q);
        } else {
            if (path.end() - it >= 3) rings.emplace_back(it, path.end());
            path.erase(it + 1, path.end());
        }
    }
    if (path.size() != 1 || rings.empty()) throw std::invalid_argument("em.mesh_polygon");
    // The bridge can start on either ring. Only the outer ring contains the leftmost vertex.
    auto leftmost = [](const Polygon& p) { return *std::min_element(p.begin(), p.end()); };
    auto outer = std::min_element(rings.begin(), rings.end(), [&](const Polygon& a, const Polygon& b) {
        return leftmost(a) < leftmost(b);
    });
    std::iter_swap(outer, rings.end() - 1);
    return rings;
}

struct BoardMesh {
    XY low, high;
    Nm depth = 0;
    int metal = 2;
    std::map<std::string, std::pair<Nm, Nm>> layers;
    Assembly domain;
    std::vector<std::string> names;
    using Terminal = std::tuple<std::string, std::string, std::string, std::string>;
    std::map<Terminal, Box3> pads;

    BoardMesh(Box box, const Em3dCutout& request, const std::string& stackup, const Manifest& records)
        : low{nm_value(box.x0), nm_value(box.y0)},
          high{nm_value(box.x1), nm_value(box.y1)}, names(request.layered_mesh->names) {
        if (std::set<std::string>(names.begin(), names.end()).size() != names.size() ||
            std::any_of(names.begin(), names.end(), blank))
            throw std::invalid_argument("em.mesh_net");
        for (const auto& ply : decode(stackup).arr_val) {
            const auto& p = ply.obj_val;
            Nm top = depth;
            auto height = p.at(p.contains("copper") ? "thickness_nm" : "height_nm").int_val;
            if (height > 100000000000LL - depth) throw std::invalid_argument("em.mesh_depth");
            depth += height;
            if (p.contains("copper")) {
                layers.emplace(p.at("copper").str_val, std::pair{top, depth});
            } else {
                domain.solids.push_back(
                    {rectangle(low[0], low[1], high[0], high[1]), top, depth, metal++, 0, 0});
            }
        }
        Nm d = nm_value(request.boundary_padding_um);
        if (d <= 0) throw std::invalid_argument("em.mesh_padding");
        metal += int(request.layered_mesh->materials.size());
        domain.bounds = {{low[0] - d, low[1] - d, -d}, {high[0] + d, high[1] + d, depth + d}};
        domain.background = 1;
        domain.instances = request.layered_mesh->components;
        Nm wall = nm_value(request.plating_um.value_or(0));
        for (auto idx : records.included) add(decode(records.geometry[idx]), wall);
        for (const auto& port : request.ports) sheet(port);
    }

    void append(Solid s) {
        s.outline = clip(std::move(s.outline), low, high);
        if (!s.outline.empty()) domain.solids.push_back(std::move(s));
    }

    void add(const Record& record, Nm wall) {
        const auto& g = record.obj_val;
        const auto& kind = g.at("kind").str_val;
        const auto& name = g.at("net").str_val;
        bool via = kind == "via";
        bool hole = kind == "pad" && g.at("type").str_val == "np_thru_hole";
        if (!hole && blank(name)) throw std::invalid_argument("em.mesh_net");
        if (!hole && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        int net = int(std::find(names.begin(), names.end(), name) - names.begin()) + 1;
        if (kind == "segment") {
            auto [a, b] = layers.at(g.at("layer").str_val);
            append({track(pair_nm(g.at("start")), pair_nm(g.at("end")), half(g.at("width_nm").int_val)), a, b,
                    metal, net, 1});
            return;
        }
        if (kind == "zone") {
            for (const auto& fill : g.at("fills").arr_val) {
                auto [a, b] = layers.at(fill.obj_val.at("layer").str_val);
                auto rings = fill_rings(fill.obj_val.at("points"));
                Solid zone{rings.back(), a, b, metal, net, 1};
                rings.pop_back();
                for (const auto& ring : g.at("cutouts").arr_val) {
                    Polygon poly;
                    for (const auto& q : ring.arr_val) poly.push_back(pair_nm(q));
                    if (poly.size() < 3) throw std::invalid_argument("em.mesh_polygon");
                    rings.push_back(std::move(poly));
                }
                for (auto& ring : rings) {
                    auto poly = clip(std::move(ring), low, high);
                    if (!poly.empty()) zone.cutouts.push_back(std::move(poly));
                }
                append(std::move(zone));
            }
            return;
        }
        if (!via && kind != "pad") throw std::invalid_argument("em.mesh_shape");
        auto at = pair_nm(g.at("at"));
        Nm diameter = via ? g.at("diameter_nm").int_val : 0;
        Nm bore = via ? g.at("drill_nm").int_val : 0;
        XY size = via ? XY{diameter, diameter} : pair_nm(g.at("size"));
        XY drill = via ? XY{bore, bore} : pair_nm(g.at("drill"));
        XY center = at;
        if (!via) {
            auto angle = std::fmod(g.at("rotation_deg").num_val, 360.);
            if (std::fmod(angle, 90.) != 0) throw std::invalid_argument("em.mesh_rotation");
            auto offset = pair_nm(g.at("offset"));
            for (int turns = (int(angle / 90) + 4) % 4; turns > 0; --turns) {
                std::swap(size[0], size[1]);
                std::swap(drill[0], drill[1]);
                offset = {offset[1], -offset[0]};
            }
            center = {at[0] + offset[0], at[1] + offset[1]};
        }
        Nm first = depth, last = 0;
        if (!hole) {
            auto shape = via ? "circle" : g.at("shape").str_val;
            Nm width = std::min(size[0], size[1]);
            Nm r = shape == "rect" ? 0 : half(width);
            if (shape == "roundrect") r = std::llround(width * g.at("corner_ratio").num_val);
            if (shape == "custom") throw std::invalid_argument("em.mesh_shape");
            for (const auto& layer : g.at("layers").arr_val) {
                auto [a, b] = layers.at(layer.str_val);
                first = std::min(first, a);
                last = std::max(last, b);
                append({pad_polygon(center, size, r), a, b, metal, net, 1});
                if (!via && !drill[0]) {
                    const auto& pad = g.at("pad").obj_val;
                    auto [x, y] = center;
                    auto u = half(size[0]), v = half(size[1]);
                    pads[{pad.at("ref").str_val, pad.at("number").str_val, layer.str_val, name}] = {
                        {x - u, y - v, a}, {x + u, y + v, b}};
                }
            }
        }
        if (drill[0] || drill[1]) {
            Nm a = via ? first : 0, b = via ? last : depth;
            Nm r = half(std::min(drill[0], drill[1]));
            if (!hole) {
                XY outer{drill[0] + 2 * wall, drill[1] + 2 * wall};
                append({pad_polygon(at, outer, r + wall), a, b, metal, net, 1, false, true});
            }
            append({pad_polygon(at, drill, r), a, b, 1, 0, 2, false, true});
        }
    }

    void sheet(const Em3dPort& port) {
        auto pad = [&](const Em3dTerminal& t) {
            auto it = pads.find({t.pad.reference, t.pad.number, t.layer, t.net});
            if (it == pads.end() || t.position_um) throw std::invalid_argument("em.mesh_port");
            return it->second;
        };
        auto a = pad(port.signal), b = pad(port.return_conductor);
        Box3 plane{};
        int axis = -1;
        for (int k = 0; k < 3; ++k) {
            Nm x = a.low[k] + a.high[k], y = b.low[k] + b.high[k];
            if (x != y) {
                if (axis != -1) throw std::invalid_argument("em.mesh_port");
                axis = k;
                plane.low[k] = std::min(a.high[k], b.high[k]);
                plane.high[k] = std::max(a.low[k], b.low[k]);
                if (plane.low[k] >= plane.high[k]) throw std::invalid_argument("em.mesh_port");
            } else {
                plane.low[k] = std::max(a.low[k], b.low[k]);
                plane.high[k] = std::min(a.high[k], b.high[k]);
            }
        }
        if (axis < 0) throw std::invalid_argument("em.mesh_port");
        int flat = axis == 0 ? 1 : 0;
        plane.high[flat] = plane.low[flat] = half(plane.low[flat] + plane.high[flat]);
        domain.sheets.push_back(plane);
    }
};

std::string components_json(const std::vector<Instance>& instances, const Mesh& mesh, std::size_t& index) {
    auto xyz = [](XYZ q) { return array(q, [](Nm v) { return std::to_string(v); }); };
    return array(instances, [&](const Instance& i) {
        auto key = mesh.instance_keys.at(index++);
        auto children = components_json(i.children, mesh, index);
        return "{\"key_sha256\":" + quote(key) + ",\"envelope_nm\":[" + xyz(i.envelope.low) + "," +
               xyz(i.envelope.high) + "],\"translation_nm\":" + xyz(i.translation) +
               ",\"quarter_turns\":" + std::to_string(i.quarter_turns) +
               ",\"net_offset\":" + std::to_string(i.net_offset) + ",\"children\":" + children + "}";
    });
}

}  // namespace

std::string export_em3d_cutout(std::string_view kicad_pcb, const Em3dCutout& request) {
    const auto board = read_kicad_pcb(kicad_pcb);
    const auto stackup = stackup_json(board);
    const auto box = region(board, request);
    const auto ports = ports_json(board, request, box);
    if (request.plating_um && !(*request.plating_um >= 0.001)) throw std::invalid_argument("em.plating_missing");
    auto options = "{\"box_nm\":" + (request.box_um ? box_json(*request.box_um) : std::string("null")) +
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
    std::string extra;
    if (request.layered_mesh) {
        BoardMesh board_mesh(box, request, stackup, out);
        const auto materials = array(request.layered_mesh->materials, [](Em3dDielectric d) {
            if (!(d.dk >= 1 && d.df >= 0)) throw std::invalid_argument("em.mesh_material");
            return "{\"dk\":" + number(d.dk) + ",\"df\":" + number(d.df) + "}";
        });
        auto mesh = layered::assemble(board_mesh.domain);
        std::set<int> used;
        for (const auto& tet : mesh.elements) {
            if (tet.net > int(board_mesh.names.size()) || (!tet.net && tet.material >= board_mesh.metal))
                throw std::invalid_argument("em.mesh_binding");
            if (tet.net) used.insert(tet.net);
        }
        if (used.size() != board_mesh.names.size()) throw std::invalid_argument("em.mesh_binding");
        auto bytes = mesh.json();
        std::size_t next = 0;
        options.pop_back();
        options +=
            ",\"layered\":{\"components\":" + components_json(board_mesh.domain.instances, mesh, next) +
            ",\"materials\":" + materials + ",\"nets\":" + array(board_mesh.names, quote) +
            ",\"mesh_sha256\":" + quote(input_sha256(bytes)) + "}}";
        extra = ",\"cache_hits\":" + std::to_string(mesh.hits) + ",\"mesh\":" + bytes;
    }
    auto index = [](std::size_t i) { return std::to_string(i); };
    return "{\"schema\":\"kr.em3d.cutout\",\"schema_version\":1,\"units\":\"nm\",\"y_axis\":\"down\","
           "\"board_sha256\":" + quote(input_sha256(kicad_pcb)) +
           ",\"request_sha256\":" + quote(input_sha256(options)) + ",\"request\":" + options +
           ",\"clip_nm\":" + box_json(box) + ",\"stackup\":" + stackup +
           ",\"geometry\":" + array(out.geometry, [](const auto& item) -> const auto& { return item; }) +
           ",\"included\":" + array(out.included, index) + ",\"excluded\":" + array(out.excluded, index) +
           ",\"excluded_nets\":" + array(out.excluded_nets, quote) + extra + "}\n";
}

}  // namespace kr
