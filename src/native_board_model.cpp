// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_board_model.hpp"

#include "board_shapes.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/placement_io.hpp"
#include "kr/text_collision_audit.hpp"
#include "obstacles.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>

namespace kr {

bool native_zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& zone) {
    if (zone.name == "$teardrop_padvia$") return true;
    const auto* attr = pcb.root.items.at(zone.top_level_index).find("attr");
    return attr && attr->find("teardrop");
}

namespace {

Vec2 up(Vec2 p) { return {p.x, -p.y}; }

std::vector<Vec2> up(std::vector<Vec2> ring) {
    for (auto& p : ring) p.y = -p.y;
    return ring;
}

Shape up(Shape shape) {
    shape.a = up(shape.a);
    shape.b = up(shape.b);
    shape.pts = up(std::move(shape.pts));
    for (auto& hole : shape.holes) hole = up(std::move(hole));
    return shape;
}

std::string dimension(double um) {
    char buf[32];
    auto end = std::to_chars(buf, buf + sizeof(buf), um, std::chars_format::fixed, 3).ptr;
    while (end[-1] == '0') --end;
    if (end[-1] == '.') --end;
    return {buf, end};
}

int via_index(Board& b, double diameter, double drill, int top, int bot, ViaKind kind,
              ViaPadstack stack = {}) {
    if (!valid_length_um(diameter) || !(drill > 0 && drill < diameter) || top < 0 || bot < top)
        throw std::invalid_argument("preflight.rules: Invalid via diameter, drill or span");
    for (std::size_t i = 0; i < b.vias.size(); ++i) {
        const auto& v = b.vias[i];
        if (v.diameter == diameter && v.drill == drill && v.top == top && v.bot == bot && v.kind == kind &&
            v.plugged_or_capped == stack.plugged_or_capped && v.backdrill_from == stack.backdrill_from &&
            v.backdrill_to == stack.backdrill_to && v.backdrill_diameter == stack.backdrill_diameter &&
            v.tertiary_from == stack.tertiary_from && v.tertiary_to == stack.tertiary_to &&
            v.tertiary_diameter == stack.tertiary_diameter)
            return static_cast<int>(i);
    }
    stack.name = "Via[" + std::to_string(top) + "-" + std::to_string(bot) + "]_" +
                 dimension(diameter) + ":" + dimension(drill) + "_um";
    stack.diameter = diameter;
    stack.drill = drill;
    stack.top = top;
    stack.bot = bot;
    stack.kind = kind;
    b.vias.push_back(std::move(stack));
    return static_cast<int>(b.vias.size()) - 1;
}

void add_nets(Board& b, const KiCadPcb& pcb, const KiCadDesignRules& rules) {
    const auto& limits = rules.board_rules;
    const auto* defaults = rules.find_net_class("Default");
    // Resolve each field in class priority order. A class can supply only a width.
    auto resolve = [&](Net& net, const std::vector<std::string>& classes) {
        auto value = [&](std::optional<double> KiCadNetClass::*field, double fallback) {
            for (const auto& name : classes) {
                const auto* c = rules.find_net_class(name);
                if (c && c->*field) return *(c->*field);
            }
            return defaults ? (defaults->*field).value_or(fallback) : fallback;
        };
        net.min_width = limits.min_track_width_um.value_or(0);
        net.width = std::max(value(&KiCadNetClass::track_width_um, 200), net.min_width);
        net.clearance = value(&KiCadNetClass::clearance_um, 200);
        if (!(net.width > 0) || !valid_length_um(net.width) || !valid_length_um(net.clearance))
            throw std::invalid_argument("preflight.rules: Invalid width or clearance for " + net.name);
        const double drill = std::max(value(&KiCadNetClass::via_drill_um, 300), limits.min_via_drill_um.value_or(0));
        const double dia = std::max({value(&KiCadNetClass::via_diameter_um, 600),
                                     limits.min_via_diameter_um.value_or(0),
                                     drill + 2 * limits.min_via_annular_width_um.value_or(0)});
        net.via = via_index(b, dia, drill, 0, static_cast<int>(b.layers.size()) - 1, ViaKind::Through);
        for (const auto& name : classes) {
            if (!net.class_name.empty()) net.class_name += ",";
            net.class_name += name;
        }
        if (net.class_name.empty()) net.class_name = "Default";
    };
    Net base;
    resolve(base, {});
    b.default_width = base.width;
    b.default_clearance = base.clearance;
    for (const auto& source : pcb.nets) {
        if (source.name.empty()) continue;
        Net net;
        net.name = source.name;
        resolve(net, rules.net_classes_for_net(source.name));
        b.nets.push_back(std::move(net));
    }
}

// The layer table and pad records already use canonical KiCad names. Keep
// these names until every index is known, then use the names KiCad reads in SES.
void session_layers(Board& b, const KiCadPcb& pcb) {
    std::set<std::string> names;
    for (auto& layer : b.layers) {
        const auto& alias = pcb.find_layer(layer.name)->user_name;
        if (!alias.empty()) layer.name = alias;
        if (!names.insert(layer.name).second)
            throw std::invalid_argument("preflight.stack: Duplicate copper layer name " + layer.name);
    }
}

// A padstack overrides the front land on individual layers, or on all
// inner layers as one group. Use the parsed nodes for the overrides.
const KiCadSExpr* land_on(const KiCadSExpr& stack, const Board& b, int layer) {
    const auto* mode = stack.find("mode");
    if (!mode || (mode->atom_at(1) != "front_inner_back" && mode->atom_at(1) != "custom" &&
                  mode->atom_at(1) != "normal"))
        throw std::invalid_argument("input.geometry: Unknown padstack mode");
    const bool grouped = mode->atom_at(1) == "front_inner_back";
    const bool inner = layer > 0 && layer + 1 < static_cast<int>(b.layers.size());
    const std::string key = inner && grouped ? "Inner" : b.layers.at(layer).name;
    const KiCadSExpr* match = nullptr;
    for (const auto* entry : stack.find_all("layer")) {
        const auto& name = entry->atom_at(1);
        if (mode->atom_at(1) == "normal" ||
            (grouped ? name != "Inner" && name != b.layers.back().name : b.layer_index(name) < 0))
            throw std::invalid_argument("preflight.stack: Unknown padstack layer " + name);
        if (name != key) continue;
        if (match || !entry->find("size"))
            throw std::invalid_argument("input.geometry: Invalid padstack land on " + name);
        match = entry;
    }
    return match;
}

// A land needs one outline. The grid uses it to find SMD terminals and
// escape sites. Separate bars and disks would look like a compound pad.
Shape rounded_land(const KiCadPad& p) {
    const double r = std::min(p.size_um.x, p.size_um.y) * *p.roundrect_rratio;
    const Vec2 center = p.position_um + rotate(p.drill_offset_um, -p.rotation_deg);
    const double x = p.size_um.x / 2 - r, y = p.size_um.y / 2 - r;
    auto world = [&](Vec2 a) { return center + rotate(a, -p.rotation_deg); };
    if (x == 0 && y == 0) return Shape::circle(center, r);
    if (x == 0 || y == 0) return Shape::capsule(world({-x, -y}), world({x, y}), r);

    // KiCad selects a full-circle count, which need not divide by four.
    // Centre the interior vertices on the diagonal of each corner. Clip
    // the outer chords against the two sides to keep the specified box.
    constexpr double pi = std::numbers::pi;
    constexpr double error_um = 1;
    const int count = r <= error_um ? 16 : static_cast<int>(std::clamp(
        std::round(pi / std::acos(1 - error_um / r)), 16.0, static_cast<double>(kMaxArcChords)));
    const int interior = (count - 1) / 4;
    const double step = 2 * pi / count;
    const double first = pi / 4 - (interior - 1) * step / 2;
    const double outer = r / std::cos(step / 2);
    const double end = (outer - r) / std::tan(first / 2);
    std::vector<Vec2> ring;
    for (int i = 0; i < 4; ++i) {
        const Vec2 corner{i == 0 || i == 3 ? -x : x, i < 2 ? -y : y};
        auto vertex = [&](Vec2 v) { ring.push_back(world(corner + rotate(v, 90.0 * i))); };
        vertex({-r, -end});
        for (int j = 0; j < interior; ++j) {
            const double angle = first + step * j;
            vertex({-outer * std::cos(angle), -outer * std::sin(angle)});
        }
        vertex({-end, -r});
    }
    return Shape::polygon(std::move(ring));
}

std::vector<Shape> pad_shapes(const KiCadPad& p, const KiCadSExpr& node, const Board& b, int layer) {
    if (const auto* stack = node.find("padstack")) {
        auto land = p;
        if (const auto* entry = land_on(*stack, b, layer)) {
            const auto& size = *entry->find("size");
            land.size_um = {size.number_at(1) * 1000, size.number_at(2) * 1000};
            if (const auto* shape = entry->find("shape")) land.pad_shape = shape->atom_at(1);
            if (const auto* offset = entry->find("offset"))
                land.drill_offset_um = {offset->number_at(1) * 1000, offset->number_at(2) * 1000};
            if (const auto* ratio = entry->find("roundrect_rratio")) land.roundrect_rratio = ratio->number_at(1);
        }
        if (!valid_length_um(land.size_um.x) || !valid_length_um(land.size_um.y) ||
            !land.size_um.x || !land.size_um.y) return {};
        if (land.pad_shape == "roundrect" && land.roundrect_rratio && *land.roundrect_rratio > 0 &&
            *land.roundrect_rratio <= 0.5) {
            return {rounded_land(land)};
        }
        return detail::checked_pad_copper(land, nullptr);
    }
    if (p.pad_shape == "trapezoid") return {detail::trapezoid_pad_shape(p, &node)};
    if (p.pad_shape == "roundrect" && !node.find("chamfer") && p.roundrect_rratio &&
        *p.roundrect_rratio > 0 && *p.roundrect_rratio <= 0.5)
        return {rounded_land(p)};
    return detail::checked_pad_copper(p, &node);
}

struct MaskRules {
    double gap = 0;
    double expansion = 0;
    double web = 0;
    bool ignore = false;

    double via_gap(const KiCadPcb& pcb, bool front, double reach) const {
        const auto tent = front ? pcb.via_defaults.tent_front : pcb.via_defaults.tent_back;
        return tent == ViaFeature::Yes ? reach : std::max(reach, reach + std::max(0.0, web - gap) + expansion);
    }
};

double length_or(const KiCadSExpr& node, const char* name, double fallback) {
    const auto* field = node.find(name);
    return field ? field->number_at(1) * 1000 : fallback;
}

bool allows_bridges(const KiCadSExpr& fp) {
    if (const auto* attr = fp.find("attr"))
        for (const auto& a : attr->items)
            if (a.atom == "allow_soldermask_bridges") return true;
    const auto* allow = fp.find("allow_soldermask_bridges");
    return allow && (allow->size() == 1 || allow->atom_at(1) == "yes" || allow->atom_at(1) == "true");
}

bool on_mask(const KiCadSExpr& node, bool front) {
    for (const auto& a : node.find("layers")->items)
        if (a.atom == "*.Mask" || a.atom == (front ? "F.Mask" : "B.Mask")) return true;
    return false;
}

// The rule engine reads a graphic's local margin. Supply the board default
// only while compiling rules, keeping the original tree for board output.
struct MaskGraphics {
    std::vector<KiCadSExpr*> inherited;
    std::vector<KiCadSExpr*> hidden;
    bool present = false;

    void collect(KiCadSExpr& parent, const MaskRules& mask, const KiCadSExpr* margin) {
        for (auto& item : parent.items) {
            if (!item.head().starts_with("fp_") && !item.head().starts_with("gr_")) continue;
            const auto* layer = item.find("layer");
            if (!layer || (layer->atom_at(1) != "F.Mask" && layer->atom_at(1) != "B.Mask")) continue;
            // Skip only the graphic during compilation. A project that ignores
            // bridges can still need the engine for other custom rules.
            if (mask.ignore) {
                hidden.push_back(&item);
                item.is_list = false;
                continue;
            }
            present = true;
            if (margin && mask.expansion != 0 && !item.find("solder_mask_margin")) {
                item.items.push_back(*margin);
                item.items.back().items.front().atom = "solder_mask_margin";
                inherited.push_back(&item);
            }
        }
    }

    void restore() const {
        for (auto* item : inherited) item->items.pop_back();
        for (auto* item : hidden) item->is_list = true;
    }
};

void add_pads(Board& b, const KiCadPcb& pcb, double hole_clearance, const MaskRules& mask) {
    // A mask opening inside every net clearance adds no constraint.
    double floor = b.default_clearance;
    for (const auto& net : b.nets) floor = std::min(floor, net.clearance);
    InputBudget budget;
    for (const auto& fp : pcb.footprints) {
        const auto& record = pcb.root.items.at(fp.top_level_index);
        const auto nodes = record.find_all("pad");
        const bool protect = !mask.ignore && !allows_bridges(record);
        const double fp_expansion = length_or(record, "solder_mask_margin", mask.expansion);
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& p = fp.pads[i];
            const bool npth = p.pad_type == "np_thru_hole";
            // apply_native_pad_clearances always adds slots, but omits round
            // holes when their clearance is zero. The hole still takes space.
            if (npth && hole_clearance == 0 && p.drill_size_um.x == p.drill_size_um.y &&
                p.effective_clearance_um(fp).value_or(0) <= 0) {
                PadClearance hole;
                hole.uuid = p.uuid;
                hole.holes.push_back(up(p.hole_shape_world().value()));
                b.pad_clearances.push_back(std::move(hole));
            }
            const auto& node = *nodes.at(i);
            const double expansion = length_or(node, "solder_mask_margin", fp_expansion);
            if (npth && p.size_um.x <= p.drill_size_um.x && p.size_um.y <= p.drill_size_um.y) {
                // An untented via can join the opening of a bare round
                // hole. A track only needs the ordinary hole clearance.
                const double reach = expansion + mask.expansion;
                if (protect && p.pad_shape == "circle" && reach > hole_clearance) {
                    for (bool front : {true, false}) {
                        if ((front ? pcb.via_defaults.tent_front : pcb.via_defaults.tent_back) == ViaFeature::Yes)
                            continue;
                        Keepout k;
                        k.kind = Keepout::Kind::Mask;
                        k.layer = b.layer_index(front ? "F.Cu" : "B.Cu");
                        k.shape = up(p.hole_shape_world().value());
                        k.clearance = 0;
                        k.via_clearance = reach;
                        b.keepouts.push_back(std::move(k));
                    }
                }
                continue;
            }
            if (p.copper_layers.empty()) continue;
            Pad pad;
            pad.ref = fp.reference;
            pad.pin = p.pad_number;
            pad.net = npth ? -1 : b.net_index(p.net_name);
            pad.pos = up(p.position_um + rotate(p.drill_offset_um, -p.rotation_deg));
            for (const auto& name : p.copper_layers) {
                const int layer = b.layer_index(name);
                auto shapes = pad_shapes(p, node, b, layer);
                if (shapes.empty())
                    throw std::invalid_argument("input.geometry: Unsupported pad " + fp.reference + "." + p.pad_number);
                const bool front = name == "F.Cu";
                const double reach = std::max(0.0, mask.gap + expansion);
                const double via = mask.via_gap(pcb, front, reach);
                const bool aperture = protect && (front || name == "B.Cu") && on_mask(node, front) &&
                                      via > std::max(floor, p.effective_clearance_um(fp).value_or(0));
                for (auto& s : shapes) {
                    budget.expand(1, 1 + s.pts.size());
                    pad.copper.push_back({layer, up(std::move(s))});
                    if (!aperture) continue;
                    Keepout k;
                    k.kind = Keepout::Kind::Mask;
                    k.layer = layer;
                    k.allowed_net = pad.net;
                    k.shape = pad.copper.back().shape;
                    k.clearance = reach;
                    k.via_clearance = via;
                    b.keepouts.push_back(std::move(k));
                }
            }
            if (pad.net >= 0) b.nets[pad.net].pads.push_back(static_cast<int>(b.pads.size()));
            b.pads.push_back(std::move(pad));
        }
    }
}

bool graphic_zone(const PlacementKeepout& area) {
    return !area.uuid.empty() && area.name == "kr_tmp_keepout:" + area.uuid;
}

// A bare PCB has no exported stroke polygons. Enclose plain KiCad stroke
// text, including the pen and all lines. The printable ASCII advances in
// text_collision_audit.cpp are less than two em. Keep the full extent on
// both sides of a justified anchor to cover mirrored and rotated text.
Shape copper_text_bounds(const KiCadSExpr& item, const KiCadFootprint* fp) {
    const auto style = drawing_text_style(item, {}, false);
    const auto& text = item.atom_at(item.head() == "gr_text" ? 1 : 2);
    const auto* at = item.find("at");
    if (!at || at->size() < 3 || style.width <= 0 || style.height <= 0 || style.thickness <= 0 ||
        (!style.face.empty() && style.face != "KiCad Font") || text.find("${") != std::string::npos ||
        text.find('%') != std::string::npos ||
        std::any_of(text.begin(), text.end(), [](unsigned char c) { return c != '\n' && (c < 32 || c > 126); }))
        throw std::invalid_argument("input.geometry: Unsupported copper text " + style.id);
    double lines = 1, width = 0, columns = 0;
    for (char c : text) {
        if (c == '\n') {
            ++lines;
            columns = 0;
        } else {
            width = std::max(width, ++columns);
        }
    }
    const auto* justify = item.find("effects")->find("justify");
    const auto aligned = [&](std::string_view a, std::string_view z) {
        return justify && std::any_of(justify->items.begin(), justify->items.end(),
                                      [&](const auto& n) { return n.atom == a || n.atom == z; });
    };
    const double x = ((aligned("left", "right") ? 2 : 1) * width * style.width + 2 * style.thickness) * 1000;
    const double y = ((aligned("top", "bottom") ? 2 : 1) * lines * (style.height + style.thickness) +
                      style.thickness) * 1000;
    if (!valid_length_um(x) || !valid_length_um(y))
        throw std::invalid_argument("input.geometry: Copper text is too large");
    Vec2 anchor{at->number_at(1) * 1000, at->number_at(2) * 1000};
    if (fp) anchor = fp->position_um + rotate(anchor, -fp->rotation_deg);
    const double angle =
        at->size() > 3 && !at->items[3].is_list && at->items[3].atom != "unlocked" ? at->number_at(3) : 0;
    auto box = Shape::rect(-x, -y, x, y);
    for (auto& p : box.pts) p = anchor + rotate(p, -angle);
    return box;
}

void add_graphics(Board& b, const KiCadSExpr& parent, const KiCadFootprint* fp) {
    for (const auto& item : parent.items) {
        const auto& kind = item.head();
        if ((!kind.starts_with("gr_") && !kind.starts_with("fp_")) || !detail::on_copper_layer(item)) continue;
        const auto* layer = item.find("layer");
        const int index = layer ? b.layer_index(layer->atom_at(1)) : -1;
        std::vector<Shape> shapes;
        if (index >= 0 && (kind == "gr_text" || kind == "fp_text")) {
            shapes.push_back(copper_text_bounds(item, fp));
            b.warnings.push_back("Copper text uses a bounding box for " + drawing_object_id(item));
        } else if (index < 0 || !detail::copper_graphic_shapes(item, fp, shapes))
            throw std::invalid_argument("input.geometry: Unsupported copper graphic " + kind);
        for (auto& shape : shapes) {
            Keepout k;
            k.layer = index;
            k.name = fp ? fp->reference : kind;
            k.shape = up(std::move(shape));
            b.keepouts.push_back(std::move(k));
        }
    }
}

// A temporary zone has no owner field. Compare the outline on KiCad's
// nanometre grid. The exporter can reverse a polygon or change its start.
bool matches_opening(const PlacementKeepout& area, const Shape& stroke) {
    const auto& ring = area.outline_um;
    constexpr double rounding = 0.002;
    if (!area.cutouts_um.empty()) return false;
    if (stroke.kind == Shape::Kind::Polygon) {
        const auto& pts = stroke.pts;
        if (pts.size() != ring.size() || !stroke.holes.empty()) return false;
        auto same = [](Vec2 p, Vec2 q) { return norm(p - q) <= rounding; };
        auto start = std::find_if(pts.begin(), pts.end(), [&](Vec2 p) { return same(p, ring.front()); });
        if (start == pts.end()) return false;
        const auto offset = static_cast<std::size_t>(start - pts.begin());
        bool forward = true, reverse = true;
        for (std::size_t i = 1; i < ring.size(); ++i) {
            forward &= same(ring[i], pts[(offset + i) % pts.size()]);
            reverse &= same(ring[i], pts[(offset + pts.size() - i) % pts.size()]);
        }
        return forward || reverse;
    }

    // Outer chords touch the stroke. A circular cutout uses inscribed
    // chords. KiCad joins the two rings with a bridge in both directions.
    const Vec2 end = stroke.kind == Shape::Kind::Circle ? stroke.a : stroke.b;
    const double inner = stroke.holes.empty() ? 0 : stroke.holes.front().r;
    if (point_in_polygon(stroke.a, ring) != (inner == 0) ||
        point_in_polygon(end, ring) != (inner == 0)) return false;
    int bridges = 0;
    Vec2 prev = ring.back();
    for (const auto p : ring) {
        const bool inside = inner > 0 && std::abs(norm(p - stroke.a) - inner) <= rounding;
        const bool was_inside = inner > 0 && std::abs(norm(prev - stroke.a) - inner) <= rounding;
        if (inside != was_inside) {
            ++bridges;
        } else if (!inside) {
            // A bridge can split a tangent before its point of contact.
            // Test the supporting line of each outer chord.
            const Vec2 edge = p - prev;
            const double a = cross(edge, stroke.a - prev), b = cross(edge, end - prev);
            const double length = norm(edge);
            if (length == 0 || a * b < 0 ||
                std::abs(std::min(std::abs(a), std::abs(b)) / length - stroke.r) > rounding ||
                dist_point_segment(p, stroke.a, end) > stroke.r + 5 + rounding) return false;
        }
        prev = p;
    }
    return bridges == (inner > 0 ? 2 : 0);
}

void add_areas(Board& b, const KiCadPcb& pcb, const PlacementBoard& layout,
               const std::vector<SolderMaskOpening>& openings, const MaskRules& mask) {
    if (std::none_of(layout.keepouts.begin(), layout.keepouts.end(), graphic_zone)) {
        add_graphics(b, pcb.root, nullptr);
        for (const auto& fp : pcb.footprints) add_graphics(b, pcb.root.items.at(fp.top_level_index), &fp);
        // A direct PCB has no temporary zones. The same openings and
        // owner nets must still reach both the grid and the verifier.
        for (const auto& opening : openings) {
            Keepout k;
            k.kind = Keepout::Kind::Mask;
            k.layer = b.layer_index(opening.copper_layer);
            k.name = opening.name;
            k.shape = up(opening.shape);
            k.allowed_net = b.net_index(opening.allowed_net_name);
            k.clearance = opening.mask_clearance_um;
            k.via_clearance = mask.via_gap(pcb, opening.copper_layer == "F.Cu", k.clearance);
            b.keepouts.push_back(std::move(k));
        }
    }
    std::set<const SolderMaskOpening*> used;
    for (const auto& area : layout.keepouts) {
        if (!area.forbid_tracks && !area.forbid_vias) continue;
        if (area.outline_um.size() < 3 || area.layers.empty())
            throw std::invalid_argument("input.geometry: Incomplete rule area " + area.name);
        Keepout k;
        k.name = area.name;
        // The round-trip tool encloses copper and mask graphics in temporary
        // zones. Only real rule areas permit copper up to the safety margin.
        if (!graphic_zone(area)) k.source = Keepout::Source::RuleArea;
        if (!area.forbid_tracks) k.kind = Keepout::Kind::Via;
        if (!area.forbid_vias) k.kind = Keepout::Kind::Wire;
        // Only the sole exposed net can enter a mask opening. An untented
        // via needs a separate web check. Keep that zone closed.
        if (graphic_zone(area) && area.layers.size() == 1 && k.kind == Keepout::Kind::All) {
            for (const auto& opening : openings) {
                const auto tent = opening.copper_layer == "F.Cu" ? pcb.via_defaults.tent_front
                                                                  : pcb.via_defaults.tent_back;
                if (tent != ViaFeature::Yes || opening.copper_layer != area.layers.front() ||
                    opening.allowed_net_name.empty() || used.contains(&opening) ||
                    !matches_opening(area, opening.shape)) continue;
                used.insert(&opening);
                k.kind = Keepout::Kind::Mask;
                k.allowed_net = b.net_index(opening.allowed_net_name);
                k.clearance = k.via_clearance = opening.mask_clearance_um;
                break;
            }
        }
        k.shape = up(Shape::polygon(area.outline_um, area.cutouts_um));
        for (const auto& layer : area.layers) {
            k.layer = b.layer_index(layer);
            if (k.layer < 0) throw std::invalid_argument("preflight.stack: Unknown rule area layer " + layer);
            b.keepouts.push_back(k);
        }
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        if (z.outline_um.size() < 3 || z.layers.empty())
            throw std::invalid_argument("input.geometry: Incomplete zone " + z.name);
        for (const auto& name : z.layers) {
            if (z.net_name.empty()) {
                Keepout k;
                k.layer = b.layer_index(name);
                k.shape = up(z.area());
                k.name = z.name;
                b.keepouts.push_back(std::move(k));
                continue;
            }
            Plane plane;
            plane.layer = b.layer_index(name);
            plane.net = b.net_index(z.net_name);
            plane.generated = native_zone_is_teardrop(pcb, z);
            plane.outline = up(z.outline_um);
            for (const auto& hole : z.cutouts_um) plane.windows.push_back(up(hole));
            b.planes.push_back(std::move(plane));
        }
    }
}

void add_kept_copper(Board& b, const KiCadPcb& pcb) {
    auto add = [&](const KiCadSegment& s) {
        b.fixed_wires.push_back({b.net_index(s.net_name), b.layer_index(s.layer), s.width_um,
                                 {up(s.start_um), up(s.end_um)}, s.locked});
    };
    for (const auto& s : pcb.segments) add(s);
    for (const auto& arc : pcb.arcs)
        for (const auto& s : arc.chords(true)) add(s);
    for (const auto& v : pcb.vias) {
        int a = b.layer_index(v.start_layer), z = b.layer_index(v.end_layer);
        if (a > z) std::swap(a, z);
        const bool outer_a = a == 0, outer_z = z == static_cast<int>(b.layers.size()) - 1;
        ViaKind kind = ViaKind::Through;
        if (v.via_type == "micro") kind = ViaKind::Micro;
        else if (!outer_a || !outer_z) kind = outer_a || outer_z ? ViaKind::Blind : ViaKind::Buried;
        // FixedVia has one diameter for the barrel span. Keep the common
        // diameter there and protect any wider lands on their own layers.
        double diameter = v.size_um;
        std::map<int, double> lands;
        if (const auto* ps = pcb.root.items.at(v.top_level_index).find("padstack")) {
            for (int layer = a; layer <= z; ++layer) {
                const auto* land = land_on(*ps, b, layer);
                const double size = land ? land->find("size")->number_at(1) * 1000 : v.size_um;
                if (!valid_length_um(size) || size <= v.drill_um)
                    throw std::invalid_argument("input.geometry: Invalid via land " + v.uuid);
                lands.emplace(layer, size);
                diameter = std::min(diameter, size);
            }
        }
        for (const auto& [layer, size] : lands) {
            if (size <= diameter) continue;
            Keepout k;
            k.layer = layer;
            k.allowed_net = b.net_index(v.net_name);
            k.shape = Shape::circle(up(v.position_um), size / 2);
            b.keepouts.push_back(std::move(k));
        }
        ViaPadstack spec;
        const auto protection = pcb.effective_protection(v);
        spec.plugged_or_capped = protection.capped == ViaFeature::Yes || protection.plug_front == ViaFeature::Yes ||
                                 protection.plug_back == ViaFeature::Yes;
        if (pcb.root.items.at(v.top_level_index).find("backdrill")) {
            spec.backdrill_from = b.layer_index(v.backdrill_start_layer);
            spec.backdrill_to = b.layer_index(v.backdrill_end_layer);
            spec.backdrill_diameter = v.backdrill_size_um;
            if (v.has_tertiary_drill()) {
                spec.tertiary_from = b.layer_index(v.tertiary_drill_start_layer);
                spec.tertiary_to = b.layer_index(v.tertiary_drill_end_layer);
                spec.tertiary_diameter = v.tertiary_drill_size_um;
                spec.drill = v.drill_um;
                if (!spec.two_face_span({a, z}, static_cast<int>(b.layers.size())).well_formed())
                    throw std::invalid_argument("input.spans: Invalid backdrill on via " + v.uuid);
            }
            const auto span = normalize_span(spec.backdrill_from, spec.backdrill_to);
            if (span.from < a || span.to > z || (span.from == a) == (span.to == z) ||
                !valid_length_um(spec.backdrill_diameter) || spec.backdrill_diameter < v.drill_um)
                throw std::invalid_argument("input.spans: Invalid backdrill on via " + v.uuid);
            b.via_span_rules.backdrill_allowed = true;
        }
        const int stack = via_index(b, diameter, v.drill_um, a, z, kind, std::move(spec));
        b.fixed_vias.push_back({b.net_index(v.net_name), stack, up(v.position_um), kind, a, z, v.locked});
    }
}

}  // namespace

RouterOptions NativeBoardModel::options() const & {
    RouterOptions opt;
    const auto& r = rules.board_rules;
    opt.edge_clearance_um = r.min_copper_edge_clearance_um.value_or(opt.edge_clearance_um);
    opt.hole_clearance_um = r.min_hole_clearance_um.value_or(opt.hole_clearance_um);
    opt.min_clearance_um = r.min_clearance_um.value_or(opt.min_clearance_um);
    opt.hole_to_hole_um = r.min_hole_to_hole_um.value_or(opt.hole_to_hole_um);
    if (engine) {
        opt.dru_engine = &*engine;
        if (const auto holes = engine->net_hole_distances()) {
            opt.hole_to_hole_um = std::max(opt.hole_to_hole_um, holes->same_um);
            opt.hole_to_hole_other_net_um = holes->other_um;
        }
    }
    return opt;
}

namespace {
NativeBoardModel build_model(BoardInput input, KiCadDesignRules rules, std::string dru_text, MaskRules mask) {
    NativeBoardModel model{std::move(input.board), std::get<KiCadPcb>(std::move(input.records)),
                           std::move(rules), std::nullopt};
    auto& b = model.board;
    auto& pcb = model.pcb;
    auto& facts = b.input.value();
    b.name = facts.source.name;
    auto layout = extract_placement_board(pcb);
    if (!layout.has_outline() || !layout.warnings.empty()) {
        std::string message = "preflight.outline: The board needs a closed Edge.Cuts outline";
        for (const auto& note : detail::outline_warnings(pcb)) message += " " + note;
        throw std::invalid_argument(message);
    }
    facts.states[InputFact::Outline] = facts.states[InputFact::Locks] = InputState::Supplied;
    facts.states[InputFact::Rules] = model.rules.net_classes.empty() ? InputState::Defaulted : InputState::Supplied;
    require_routing_input(b);
    for (const auto& name : pcb.copper_layer_names())
        b.layers.push_back({name, pcb.find_layer(name)->kind == KiCadLayerKind::Power});
    for (auto& ring : layout.outlines) b.boundaries.push_back(up(std::move(ring)));
    for (auto& hole : layout.cutouts) b.cutouts.push_back(up(std::move(hole)));
    add_nets(b, pcb, model.rules);
    const auto* setup = pcb.root.find("setup");
    if (setup) {
        mask.gap = std::max(mask.gap, length_or(*setup, "solder_mask_to_copper_clearance", 0));
        mask.web = length_or(*setup, "solder_mask_min_width", 0);
        mask.expansion = length_or(*setup, "pad_to_mask_clearance", 0);
    }
    add_pads(b, pcb, model.options().hole_clearance_um, mask);
    b.warnings = model.rules.warnings;
    const bool footprint_zones = std::any_of(pcb.footprints.begin(), pcb.footprints.end(), [&](const auto& fp) {
        return pcb.root.items.at(fp.top_level_index).find("zone") != nullptr;
    });
    const bool use_rules = !dru_text.empty() || !model.rules.custom_rules.empty() || footprint_zones;
    const bool temporary = std::any_of(layout.keepouts.begin(), layout.keepouts.end(), graphic_zone);
    MaskGraphics graphics;
    const auto* margin = setup ? setup->find("pad_to_mask_clearance") : nullptr;
    graphics.collect(pcb.root, mask, margin);
    for (const auto& fp : pcb.footprints)
        graphics.collect(pcb.root.items.at(fp.top_level_index), mask, margin);
    if (use_rules || temporary || graphics.present) {
        DruEngineConfig config;
        config.raw_dru_text = std::move(dru_text);
        config.solder_mask_to_copper_clearance_um = mask.gap;
        auto& engine = model.engine.emplace(DruRuleEngine::compile(pcb, model.rules, config));
        if (!engine.ok()) throw std::invalid_argument("preflight.rules: " + engine.errors().front());
        for (const auto& warning : engine.warnings()) b.warnings.push_back(warning);
    }
    graphics.restore();
    if (model.engine) add_areas(b, pcb, layout, model.engine->solder_mask_openings(), mask);
    else add_areas(b, pcb, layout, {}, mask);
    // The board now has the mask obstacles. Only retain the engine for
    // custom rules and footprint zones, as before.
    if (!use_rules) model.engine.reset();
    add_kept_copper(b, pcb);
    const auto opt = model.options();
    detail::apply_native_pad_clearances(b, pcb, opt.hole_clearance_um, opt.min_clearance_um);
    session_layers(b, pcb);
    return model;
}

// KiCadBoardRules does not carry the mask gap. Read the same field as
// DruRuleEngine::compile_from_files without opening the PCB a second time.
MaskRules project_mask_rules(std::string_view project) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(project).parse(root, error))
        throw std::invalid_argument("preflight.rules: " + error);
    MaskRules mask;
    const auto* value = &root;
    for (const auto* key : {"board", "design_settings"}) {
        auto it = value->obj_val.find(key);
        if (it == value->obj_val.end()) return mask;
        value = &it->second;
    }
    auto setting = [&](const char* group, const char* key) -> const detail::JsonValue* {
        const auto section = value->obj_val.find(group);
        if (section == value->obj_val.end()) return nullptr;
        const auto& fields = section->second.obj_val;
        const auto field = fields.find(key);
        return field == fields.end() ? nullptr : &field->second;
    };
    if (const auto* gap = setting("rules", "solder_mask_to_copper_clearance"))
        mask.gap = std::max(0.0, gap->num_val * 1000);
    if (const auto* severity = setting("rule_severities", "solder_mask_bridge"))
        mask.ignore = severity->str_val == "ignore";
    return mask;
}
}  // namespace

NativeBoardModel make_native_board_for_routing(BoardInput input, KiCadDesignRules rules, std::string dru_text) {
    return build_model(std::move(input), std::move(rules), std::move(dru_text), {});
}

NativeBoardModel native_board_snapshot(std::string_view pcb, const std::string& project, const std::string& dru) {
    KiCadDesignRules rules;
    if (!project.empty()) rules = parse_kicad_project_rules(project);
    if (!dru.empty()) rules.custom_rules = parse_kicad_dru_rules(dru, &rules.warnings);
    return build_model(read_kicad_input(pcb, "snapshot.kicad_pcb"), std::move(rules), dru,
                       project.empty() ? MaskRules{} : project_mask_rules(project));
}

NativeBoardModel load_native_board_for_routing(const std::string& pcb_path) {
    const auto bytes = read_file(pcb_path);
    auto input = detect_board_format(pcb_path, bytes) == BoardFormatKind::HyperRouteHr
        ? read_hr_input(bytes, pcb_path) : read_kicad_input(bytes, pcb_path);
    KiCadDesignRules rules;
    MaskRules mask;
    auto& sources = input.board.input->supplements;
    if (const auto project = load_companion_project(pcb_path)) {
        rules = parse_kicad_project_rules(*project);
        mask = project_mask_rules(*project);
        sources.push_back({std::filesystem::path(pcb_path).replace_extension(".kicad_pro").string(),
                           input_sha256(*project), "project rules"});
    }
    auto dru = load_companion_dru_text(pcb_path);
    if (!dru.empty()) {
        rules.custom_rules = parse_kicad_dru_rules(dru, &rules.warnings);
        sources.push_back({std::filesystem::path(pcb_path).replace_extension(".kicad_dru").string(),
                           input_sha256(dru), "custom rules"});
    }
    return build_model(std::move(input), std::move(rules), std::move(dru), mask);
}

}  // namespace kr
