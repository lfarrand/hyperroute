// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/silk_refdes_placer.hpp"

#include "kr/gui_schematic.hpp"
#include "kr/placement_io.hpp"
#include "board_shapes.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
using Node = KiCadSExpr;
using Options = SilkRefdesOptions;
using Label = SilkRefdesPlacement;
constexpr double um = 1000;

void validate(const Options& o) {
    for (double v : {o.preferred_height_mm, o.min_height_mm, o.min_stroke_mm, o.compact_below_mm,
                     o.compact_width_scale, o.min_ink_gap_mm, o.mask_clearance_mm, o.hole_clearance_mm,
                     o.edge_clearance_mm, o.silk_clearance_mm, o.courtyard_gap_mm}) {
        if (!std::isfinite(v) || v < 0) throw std::invalid_argument("Invalid silk dimension");
    }
    if (o.min_height_mm <= 0 || o.preferred_height_mm < o.min_height_mm || o.min_stroke_mm <= 0 ||
        o.compact_width_scale < 1 || o.min_ink_gap_mm <= 0)
        throw std::invalid_argument("Invalid silk readability limits");
}

const Node& required(const Node& n, std::string_view key) {
    if (const auto* child = n.find(key)) return *child;
    throw std::invalid_argument("Missing " + std::string(key) + " in " + n.head());
}

bool has(const Node* n, std::string_view key) {
    return n && std::any_of(n->items.begin(), n->items.end(), [&](const Node& item) {
        return !item.is_list && item.atom == key;
    });
}

bool flag(const Node* n, std::string_view key) {
    if (const auto* f = n ? n->find(key) : nullptr)
        return f->size() == 1 || f->atom_at(1) == "yes" || f->atom_at(1) == "true";
    return n && std::any_of(n->items.begin(), n->items.end(), [&](const Node& item) {
        return !item.is_list && !item.quoted && item.atom == key;
    });
}

double length(const Node* n, std::string_view key, double fallback = 0) {
    const auto* v = n ? n->find(key) : nullptr;
    return v ? v->number_at(1) * um : fallback;
}

Vec2 xy(const Node& n) { return {n.number_at(1) * um, n.number_at(2) * um}; }
Vec2 centre(Box b) { return {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}; }
Shape rect(Box b) { return Shape::rect(b.x0, b.y0, b.x1, b.y1); }

Box world_box(Box b, Vec2 at, double angle) {
    Box result;
    for (auto p : rect(b).pts) result.add(at + rotate(p, -angle));
    return result;
}

// Ask the same stroke renderer used by the drawing audit for the ink envelope.
// Alignment of single glyphs at either end gives their two side bearings.
Box ink(const std::string& text, const DrawingTextStyle& style, double ax = 0.5, double ay = 0.5) {
    schematic::Sheet sheet;
    sheet.texts.push_back({schematic::Ink::Label, {}, text, style.height, false, ax, ay, style});
    std::vector<DrawingBounds> bounds;
    if (!audit_sheet(sheet, bounds).unavailable.empty() || bounds.empty())
        throw std::invalid_argument("Cannot measure silk text " + text);
    const auto& b = bounds.front();
    return {b.left * um, b.top * um, b.right * um, b.bottom * um};
}

// Minimum horizontal separation of adjacent stroke centrelines per mm of
// character width. The near-zero pen removes ink inflation and pen allowance.
double separation(const std::string& text) {
    static const auto bearings = [] {
        std::map<char, Vec2> table;
        const DrawingTextStyle unit{"", "", 1, 1, 1e-9, false};
        for (int c = 33; c <= 126; ++c) {
            const std::string glyph(1, static_cast<char>(c));
            table[glyph[0]] = {ink(glyph, unit, 0).x0 / um, -ink(glyph, unit, 1).x1 / um};
        }
        return table;
    }();
    double least = 1e30;
    double right = 1e30;
    for (char c : text) {
        if (c == ' ') {
            right = 1e30;
            continue;
        }
        const auto it = bearings.find(c);
        if (it == bearings.end()) throw std::invalid_argument("Unsupported reference glyph");
        const auto b = it->second;
        least = std::min(least, right + b.x);
        right = b.y;
    }
    return least;
}

void read_pose(Label& label, const Node& n, const Transform& world) {
    const auto& at = required(n, "at");
    label.anchor_um = world.apply(xy(at));
    label.angle_deg = at.size() > 3 && !at.items[3].is_list ? at.number_at(3) : 0;
    const auto style = drawing_text_style(n, "", false);
    label.height_mm = style.height;
    label.width_mm = style.width;
    label.stroke_mm = style.thickness;
    const auto* j = required(n, "effects").find("justify");
    const auto align = [j](const char* lo, const char* hi) {
        return has(j, lo) ? 0.0 : has(j, hi) ? 1.0 : 0.5;
    };
    const auto local = ink(label.ref, style, align("left", "right"), align("top", "bottom"));
    label.bounds_um = world_box(local, label.anchor_um, label.angle_deg);
}

struct Obstacle {
    Shape shape;
    double gap;
    std::string_view reason;
};

struct Face {
    std::vector<Obstacle> fixed;
    detail::SpatialIndex index;
    // Incremental interval index of manual and accepted automatic reservations.
    std::multimap<double, Box> labels;
    double max_width = 0;

    void reserve(Box box) {
        labels.emplace(box.x0, box);
        max_width = std::max(max_width, box.x1 - box.x0);
    }

    void build() {
        std::vector<Box> boxes;
        for (const auto& f : fixed) boxes.push_back(f.shape.bbox().inflated(f.gap + kZeroGap));
        index.build(boxes, 2500);
    }

    bool clear(Box box, const PlacementBoard& board, const Options& o,
               std::vector<std::string>* issues = nullptr) const {
        const auto candidate = rect(box);
        bool ok = true;
        auto reject = [&](std::string_view reason) {
            ok = false;
            if (issues && std::find(issues->begin(), issues->end(), reason) == issues->end())
                issues->emplace_back(reason);
        };
        if (!board.inside_outline(centre(box))) reject("edge or cutout");
        index.query(box, [&](int i) {
            const auto& f = fixed[static_cast<std::size_t>(i)];
            if (dist_shape_shape(candidate, f.shape) <= f.gap + kZeroGap) reject(f.reason);
            return ok || issues != nullptr;
        });
        const double gap = o.silk_clearance_mm * um + kZeroGap;
        for (auto it = labels.lower_bound(box.x0 - max_width - gap);
             it != labels.end() && it->first <= box.x1 + gap; ++it) {
            const auto& b = it->second;
            if (b.y1 + gap >= box.y0 && b.y0 <= box.y1 + gap &&
                dist_shape_shape(candidate, rect(b)) <= gap) {
                reject("reference overlap");
                break;
            }
        }
        return ok;
    }
};

using Faces = std::array<Face, 2>;

void add_pad(Faces& faces, const KiCadPad& pad, const Node& n, double margin, const Options& o) {
    if (auto hole = pad.hole_shape_world())
        for (auto& face : faces) face.fixed.push_back({*hole, o.hole_clearance_mm * um, "hole"});
    const auto* layers = n.find("layers");
    const bool both = has(layers, "*.Mask") || has(layers, "F&B.Mask");
    const bool front = both || has(layers, "F.Mask"), back = both || has(layers, "B.Mask");
    if (!front && !back) return;
    margin = length(&n, "solder_mask_margin", margin);
    auto opening = pad;
    if (pad.pad_shape != "custom") {
        opening.size_um = pad.size_um + Vec2{2 * margin, 2 * margin};
        if (std::min(opening.size_um.x, opening.size_um.y) <= 0) return;
    }
    auto shapes = detail::checked_pad_copper(opening, &n);
    if (shapes.empty()) throw std::invalid_argument("Incomplete mask geometry on " + pad.footprint_ref);
    if (pad.pad_shape == "roundrect" && margin != 0) {
        // A mask offset changes the corner radius by the offset itself.
        const double r = std::min(pad.size_um.x, pad.size_um.y) * pad.roundrect_rratio.value() + margin;
        shapes.clear();
        append_rounded_rect_shapes(pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg),
                                   opening.size_um, std::max(0.0, r), pad.rotation_deg, shapes);
    }
    const double gap = o.mask_clearance_mm * um + (pad.pad_shape == "custom" ? std::max(0.0, margin) : 0);
    for (const auto& shape : shapes) {
        if (front) faces[0].fixed.push_back({shape, gap, "mask opening"});
        if (back) faces[1].fixed.push_back({shape, gap, "mask opening"});
    }
}

// Preserve fixed artwork on both the board and individual footprints.
void graphic(Face& face, const Node& n, const Transform& world, bool mask, const Options& o) {
    const auto* stroke = n.find("stroke");
    const double radius = length(stroke ? stroke : &n, "width", 120) / 2;
    const auto add = [&](Shape s) {
        face.fixed.push_back({std::move(s), (mask ? o.mask_clearance_mm : o.silk_clearance_mm) * um,
                              mask ? "mask opening" : "silk graphic"});
    };
    const auto shape = detail::read_outline_shape(n, [&](Vec2 p) { return world.apply(p); },
                                                  required(n, "layer").atom_at(1));
    const auto* fill = n.find("fill");
    const bool solid = has(fill, "yes") || has(fill, "solid") || (!fill && n.head().ends_with("_poly"));
    if (shape.kind == detail::OutlineShape::Kind::Circle) {
        auto circle = Shape::circle(shape.center, shape.radius_um + radius);
        if (!solid && shape.radius_um > radius)
            circle.holes.push_back(Shape::circle(shape.center, shape.radius_um - radius));
        add(std::move(circle));
        return;
    }
    const auto segments = detail::outline_segments(shape, radius);
    if (segments.empty()) throw std::invalid_argument("Unsupported silk or mask graphic " + n.head());
    std::vector<Vec2> points;
    for (const auto& s : segments) {
        add(Shape::capsule(s.a, s.b, s.half_stroke_um));
        if (solid) points.push_back(s.a);
    }
    if (points.size() >= 3) add(Shape::polygon(std::move(points)));
}

struct Reference {
    const Node* node;
    Transform world;
    Box courtyard;
    Label label;
    bool back() const { return label.layer.front() == 'B'; }
};

void collect(Faces& faces, std::vector<Reference>& refs, const Node& parent, const KiCadFootprint* fp,
             Box courtyard, bool locked, const Options& o) {
    const Transform world = fp ? Transform{fp->position_um, -fp->rotation_deg} : Transform{};
    for (const auto& n : parent.items) {
        const auto* layer = n.find("layer");
        if (!layer) continue;
        const auto& name = layer->atom_at(1);
        if (name == "Edge.Cuts") {
            // Include the sagitta in the indexed boundary so a chord cannot
            // expose a sliver of a concave edge or of an interior cutout.
            const auto shape = detail::read_outline_shape(n, [&](Vec2 p) { return world.apply(p); });
            if (shape.kind == detail::OutlineShape::Kind::Unsupported)
                throw std::invalid_argument("Unsupported Edge.Cuts geometry");
            for (const auto& s : detail::outline_segments(shape, 0))
                for (auto& face : faces)
                    face.fixed.push_back({Shape::capsule(s.a, s.b, s.half_stroke_um),
                                          o.edge_clearance_mm * um, "edge or cutout"});
            continue;
        }
        const bool mask = name == "F.Mask" || name == "B.Mask";
        if (!mask && name != "F.SilkS" && name != "B.SilkS" &&
            name != "F.Silkscreen" && name != "B.Silkscreen") continue;
        auto& face = faces[name.front() == 'B'];
        const auto& kind = n.head();
        if (kind != "property" && kind != "fp_text" && kind != "gr_text") {
            graphic(face, n, world, mask, o);
            continue;
        }
        if (flag(&n, "hide") || flag(n.find("effects"), "hide")) continue;
        Label label;
        label.layer = name;
        label.ref = n.atom_at(kind == "gr_text" ? 1 : 2);
        if (label.ref.empty()) continue;
        if (!mask && fp && ((kind == "property" && n.atom_at(1) == "Reference") ||
                            (kind == "fp_text" && n.atom_at(1) == "reference"))) {
            label.uuid = fp->uuid;
            label.manual_override = locked || flag(&n, "locked") || o.manual_overrides.contains(label.ref) ||
                                    (!fp->uuid.empty() && o.manual_overrides.contains(fp->uuid));
            if (label.manual_override) read_pose(label, n, world);
            refs.push_back({&n, world, courtyard, std::move(label)});
        } else {
            if (fp && (label.ref == "%R" || label.ref == "${REFERENCE}")) label.ref = fp->reference;
            if (fp && (label.ref == "%V" || label.ref == "${VALUE}")) label.ref = fp->value;
            read_pose(label, n, world);
            face.fixed.push_back({rect(label.bounds_um), (mask ? o.mask_clearance_mm : o.silk_clearance_mm) * um,
                                  mask ? "mask opening" : "silk text"});
        }
    }
}

void obstacles(Faces& faces, std::vector<Reference>& refs, const KiCadPcb& pcb,
               const PlacementBoard& board, const Options& o) {
    const auto groups = board.locked_group_members();
    const double margin = length(pcb.root.find("setup"), "pad_to_mask_clearance");
    std::map<std::size_t, const PlacementPart*> parts;
    for (const auto& part : board.parts) parts.emplace(part.top_level_index, &part);
    collect(faces, refs, pcb.root, nullptr, {}, false, o);
    for (const auto& fp : pcb.footprints) {
        const auto& node = pcb.root.items.at(fp.top_level_index);
        const auto pads = node.find_all("pad");
        if (pads.size() != fp.pads.size()) throw std::invalid_argument("Incomplete pads on " + fp.reference);
        const double local_margin = length(&node, "solder_mask_margin", margin);
        Box pads_box;
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            add_pad(faces, pad, *pads.at(i), local_margin, o);
            pads_box.add(pad.copper_shape_world().bbox());
        }
        Box courtyard;
        if (auto it = parts.find(fp.top_level_index); it != parts.end()) {
            const auto& envelope = it->second->assembly_envelope();
            courtyard = envelope.bbox_um;
            for (const auto& shape : envelope.shapes_world)
                faces[fp.layer == "B.Cu"].fixed.push_back({shape, 0, "courtyard"});
        }
        if (courtyard.empty()) courtyard = pads_box;
        if (courtyard.empty()) courtyard.add(fp.position_um);
        collect(faces, refs, node, &fp, courtyard, fp.locked || groups.contains(fp.uuid), o);
    }
    for (const auto& via : pcb.vias) {
        const auto protection = pcb.effective_protection(via);
        for (bool back : {false, true}) {
            if (via.spans_layer(back ? "B.Cu" : "F.Cu") &&
                (back ? protection.tent_back : protection.tent_front) != ViaFeature::Yes)
                faces[back].fixed.push_back({Shape::circle(via.position_um, via.size_um / 2),
                                             o.mask_clearance_mm * um, "mask opening"});
        }
    }
    for (auto& face : faces) face.build();
}

void pin(Label& label, Face& face, const PlacementBoard& board, const Options& o) {
    auto& issues = label.manual_violations;
    if (label.height_mm < o.min_height_mm) issues.emplace_back("height");
    if (label.stroke_mm < o.min_stroke_mm) issues.emplace_back("stroke");
    if (separation(label.ref) * label.width_mm - label.stroke_mm < o.min_ink_gap_mm)
        issues.emplace_back("glyph spacing");
    face.clear(label.bounds_um, board, o, &issues);
    face.reserve(label.bounds_um);
}

// Check at the actual local coordinate that will be printed, including the
// board-to-footprint conversion and the file's one-nanometre grid.
Vec2 local_at(const Transform& world, Vec2 anchor) {
    const auto p = rotate(anchor - world.offset, -world.rot_deg);
    return {std::round(p.x * um) / um, std::round(p.y * um) / um};
}

double round_up_mm(double mm) { return std::ceil(mm * 1e6) / 1e6; }

void place(Reference& ref, Face& face, const PlacementBoard& board, const Options& o) {
    auto& label = ref.label;
    const auto c = centre(ref.courtyard);
    const auto gap = separation(label.ref);
    label.stroke_mm = round_up_mm(o.min_stroke_mm);
    const auto min_width = gap > 0 ? (label.stroke_mm + o.min_ink_gap_mm) / gap : 0;
    const auto boundary = ref.courtyard.inflated(o.courtyard_gap_mm * um);
    const bool back = ref.back();
    Box local;
    for (const double h : {o.preferred_height_mm, (o.preferred_height_mm + o.min_height_mm) / 2,
                           o.min_height_mm}) {
        label.height_mm = round_up_mm(h);
        const auto scale = h < o.compact_below_mm ? o.compact_width_scale : 1.0;
        label.width_mm = round_up_mm(std::max(h * scale, min_width));
        local = ink(label.ref, {"", "", label.width_mm, label.height_mm, label.stroke_mm, back});
        if (gap <= 0) break;
        for (double angle : {0.0, 90.0}) {
            if (angle && !o.allow_vertical) continue;
            const auto b = world_box(local, {}, angle);
            const double north = boundary.y0 - b.y1, south = boundary.y1 - b.y0;
            const double west = boundary.x0 - b.x1, east = boundary.x1 - b.x0;
            const auto mid = c - centre(b);
            for (auto anchor : {Vec2{mid.x, north}, Vec2{mid.x, south}, Vec2{east, mid.y}, Vec2{west, mid.y},
                                Vec2{east, north}, Vec2{west, north}, Vec2{east, south}, Vec2{west, south}}) {
                label.anchor_um = ref.world.apply(local_at(ref.world, anchor));
                label.bounds_um = world_box(local, label.anchor_um, angle);
                if (!face.clear(label.bounds_um, board, o)) continue;
                label.angle_deg = angle;
                face.reserve(label.bounds_um);
                return;
            }
        }
    }
    label.demoted_to_fab_reason = gap <= 0 ? "insufficient inter-glyph spacing" :
                                             "no clear silk anchor at readable size";
    label.layer = back ? "B.Fab" : "F.Fab";
    label.anchor_um = ref.world.apply(local_at(ref.world, c));
    label.bounds_um = world_box(local, label.anchor_um, 0);
}

struct Edit {
    std::size_t start, end;
    std::string text;
};

void patch(const Reference& ref, std::vector<Edit>& edits) {
    auto replace = [&](const Node& node, std::string text) {
        edits.push_back({node.byte_start, node.byte_end, std::move(text)});
    };
    const auto& l = ref.label;
    const auto local = local_at(ref.world, l.anchor_um);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6) << "(at " << local.x / um << ' ' << local.y / um
        << ' ' << static_cast<int>(l.angle_deg) << ')';
    replace(required(*ref.node, "at"), out.str());
    out.str("");
    out << "(effects (font (size " << l.height_mm << ' ' << l.width_mm << ") (thickness "
        << l.stroke_mm << "))" << (ref.back() ? " (justify mirror)" : "") << ')';
    replace(required(*ref.node, "effects"), out.str());
    if (!l.demoted_to_fab_reason.empty())
        replace(required(*ref.node, "layer").items.at(1), quote_kicad_string(l.layer));
}
}  // namespace

std::vector<SilkRefdesPlacement> SilkRefdesPlacer::apply(KiCadPcb& pcb, const SilkRefdesOptions& o) {
    validate(o);
    const auto board = extract_placement_board(pcb);
    if (!board.has_outline() || !board.warnings.empty())
        throw std::invalid_argument("Silk placement needs a closed board outline");
    Faces faces;
    std::vector<Reference> refs;
    obstacles(faces, refs, pcb, board, o);
    std::sort(refs.begin(), refs.end(), [](const Reference& a, const Reference& b) {
        return std::tie(a.label.ref, a.label.uuid, a.node->byte_start) <
               std::tie(b.label.ref, b.label.uuid, b.node->byte_start);
    });

    std::vector<Label> report;
    std::vector<Edit> edits;
    for (auto& ref : refs) {
        if (!ref.label.manual_override) continue;
        pin(ref.label, faces[ref.back()], board, o);
        report.push_back(ref.label);
    }
    for (auto& ref : refs) {
        if (ref.label.manual_override) continue;
        place(ref, faces[ref.back()], board, o);
        patch(ref, edits);
        report.push_back(std::move(ref.label));
    }
    if (!edits.empty()) {
        std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.start < b.start; });
        std::string result;
        std::size_t pos = 0;
        for (const auto& edit : edits) {
            result.append(pcb.raw_text, pos, edit.start - pos);
            result += edit.text;
            pos = edit.end;
        }
        result.append(pcb.raw_text, pos);
        pcb = read_kicad_pcb(result, UnknownBoardToken::Preserve);
    }
    return report;
}

}  // namespace kr
