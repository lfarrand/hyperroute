// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_pad_cutout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/decoupling_names.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {
namespace {

Vec2 center(Box b) { return {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}; }

bool candidate(const KiCadFootprint& fp, const std::set<std::string>& refs,
               const std::map<std::string, std::string>& mates) {
    const auto& ref = fp.reference;
    if (is_capacitor_reference(ref)) {
        const auto [a, b] = decoupling_terminals(fp);
        if (!a || !b || a->net_name == b->net_name || a->net_name.empty() || b->net_name.empty() ||
            refs.contains(a->net_name) || refs.contains(b->net_name)) return false;
        // A capacitor across the two legs is a shunt.
        const auto it = mates.find(a->net_name);
        return it == mates.end() || it->second != b->net_name;
    }
    const auto family = ref.substr(0, ref.find_first_of("0123456789"));
    return family == "J" || family == "P" || family == "CN" || family == "L" ||
           family == "FL" || family == "CMC" || fp.library_id.starts_with("Connector") ||
           fp.library_id.find("Choke") != std::string::npos;
}

std::optional<double> height(const KiCadStackup& stack, const std::string& layer, const std::string& plane) {
    if (!stack.has_stackup) return {};
    double h = 0;
    for (const auto* ply : stack.dielectrics_between(layer, plane)) {
        if (!ply->thickness_um || !(*ply->thickness_um > 0)) return {};
        h += *ply->thickness_um;
    }
    if (h > 0 && std::isfinite(h)) return h;
    return {};
}

// Use the pad axis transverse to the entering trace. An unrelated neck-down farther
// along the same net must not change the comparison. Prefer the widest entry.
void measure_entry(PadCutoutCheck& row, const KiCadPad& pad, const Shape& copper,
                   const std::vector<const KiCadSegment*>& segments) {
    for (const auto* s : segments) {
        if (s->layer != row.layer || s->width_um < row.trace_width_um || s->length_um() <= kZeroGap ||
            !shapes_connect(copper, Shape::capsule(s->start_um, s->end_um, s->width_um / 2))) continue;
        const Vec2 d = rotate(s->end_um - s->start_um, pad.rotation_deg);
        const double width = std::abs(d.x) > std::abs(d.y) + kZeroGap ? pad.size_um.y : pad.size_um.x;
        if (s->width_um == row.trace_width_um && width >= row.pad_width_um) continue;
        row.trace_width_um = s->width_um;
        row.pad_width_um = width;
    }
}

void check_plane(PadCutoutCheck& row, const KiCadPcb& pcb, const Shape& pad,
                 const std::vector<const KiCadPad*>& partners, const std::set<std::string>& refs) {
    Box target = pad.bbox();
    const Vec2 pos = center(target);
    const std::vector<Vec2>* opening = nullptr;
    bool solid = false;
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || !refs.contains(zone.net_name) || !zone.on_layer(row.reference_layer) ||
            !point_in_polygon(pos, zone.outline_um)) continue;
        for (const auto& ring : zone.cutouts_um) {
            if (dist_shape_shape(pad, Shape::polygon(ring)) > kZeroGap) continue;
            if (opening) {
                row.unassessed_reason = "multiple cutouts";
                return;
            }
            opening = &ring;
            row.reference_net = zone.net_name;
        }
        for (const auto& fill : zone.filled_polygons) {
            if (fill.layer == row.reference_layer && point_in_polygon(pos, fill.pts_um)) {
                solid = true;
                row.reference_net = zone.net_name;
            }
        }
    }
    if (!opening) {
        if (solid) row.findings.push_back({"pad.ground_cut_missing"});
        else row.unassessed_reason = "no reference fill or explicit cutout";
        return;
    }
    if (solid && point_in_polygon(pos, *opening)) {
        row.unassessed_reason = "reference fill conflicts with cutout";
        return;
    }

    // A shared hole is centered on the envelope of both pads. A separate hole
    // is centered on just one pad, even when the other leg is on the same part.
    const auto hole = Shape::polygon(*opening);
    for (const auto* other : partners) {
        if (!other->on_layer(row.layer)) continue;
        const auto shape = other->copper_shape_world();
        if (dist_shape_shape(shape, hole) <= kZeroGap) target.add(shape.bbox());
    }
    const auto box = hole.bbox();
    const auto delta = center(box) - center(target);
    row.offset_um = delta;
    row.overhang_um = std::max((box.x1 - box.x0) - (target.x1 - target.x0),
                               (box.y1 - box.y0) - (target.y1 - target.y0)) / 2;
    // Note 1 reports overshoot at +0.20 mm. Separate size from displacement.
    if (*row.overhang_um >= 200 - kZeroGap) row.findings.push_back({"pad.ground_cut_oversized"});
    if (norm(delta) > kZeroGap) row.findings.push_back({"pad.ground_cut_asymmetric"});
}

std::string adjacent(const KiCadPcb& pcb, std::string_view side) {
    const auto layers = pcb.copper_layer_names();
    if (layers.size() < 2) return {};
    return side == "F.Cu" ? layers[1] : layers[layers.size() - 2];
}

}  // namespace

std::vector<PadCutoutCheck> audit_pad_cutouts(
    const KiCadPcb& pcb, const std::map<std::string, std::string>& mates,
    const std::map<std::string, std::vector<const KiCadSegment*>>& segments,
    const std::set<std::string>& reference_nets) {
    std::vector<PadCutoutCheck> rows;
    if (mates.empty()) return rows;
    std::map<std::string, std::vector<const KiCadPad*>> pads;
    for (const auto& fp : pcb.footprints) {
        if (!candidate(fp, reference_nets, mates)) continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "smd" || pad.pad_type == "connect") pads[pad.net_name].push_back(&pad);
        }
    }
    for (const auto& [net, mate] : mates) {
        const auto tracks = segments.find(net);
        if (tracks == segments.end()) continue;
        for (const auto* pad : pads[net]) {
            PadCutoutCheck row;
            row.pad = {pad->footprint_ref, pad->pad_number};
            row.net = net;
            row.layer = pad->on_layer("F.Cu") ? "F.Cu" : "B.Cu";
            if (!pad->on_layer(row.layer)) continue;
            const auto copper = pad->copper_shape_world();
            measure_entry(row, *pad, copper, tracks->second);
            if (row.trace_width_um <= 0 || row.pad_width_um <= row.trace_width_um + kZeroGap) continue;
            row.reference_layer = adjacent(pcb, row.layer);
            row.height_um = height(pcb.stackup, row.layer, row.reference_layer);
            if (!row.height_um) row.unassessed_reason = "missing stackup height";
            else check_plane(row, pcb, copper, pads[mate], reference_nets);
            rows.push_back(std::move(row));
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return std::tie(a.pad.reference, a.pad.number, a.net, a.layer) <
               std::tie(b.pad.reference, b.pad.number, b.net, b.layer);
    });
    return rows;
}

std::string format_pad_cutouts_json(const std::vector<PadCutoutCheck>& checks,
                                    std::string (*quote)(std::string_view)) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(12);
    auto number = [&](std::optional<double> value) {
        if (value && std::isfinite(*value)) out << (*value == 0 ? 0.0 : *value);
        else out << "null";
    };
    out << R"({"model":"Bare pads only. ESD diodes and connector shells are unmodeled. Exact TDR impedance requires a 3D field solver.","checks":[)";
    for (const auto& r : checks) {
        if (&r != &checks.front()) out << ',';
        const char* status = !r.unassessed_reason.empty() ? "unassessed" : r.findings.empty() ? "clear" : "advisory";
        out << "{\"ref\":" << quote(r.pad.reference) << ",\"pad\":" << quote(r.pad.number)
            << ",\"net\":" << quote(r.net) << ",\"layer\":" << quote(r.layer)
            << ",\"reference_layer\":" << quote(r.reference_layer) << ",\"reference_net\":" << quote(r.reference_net)
            << ",\"status\":" << quote(status) << ",\"reason\":" << quote(r.unassessed_reason)
            << ",\"pad_width_um\":";
        number(r.pad_width_um);
        out << ",\"trace_width_um\":";
        number(r.trace_width_um);
        out << ",\"height_um\":";
        number(r.height_um);
        out << ",\"overhang_um\":";
        number(r.overhang_um);
        out << ",\"offset_um\":";
        if (r.offset_um) {
            out << '[';
            number(r.offset_um->x);
            out << ',';
            number(r.offset_um->y);
            out << ']';
        } else out << "null";
        out << ",\"findings\":[";
        for (const auto& finding : r.findings) {
            if (&finding != &r.findings.front()) out << ',';
            out << "{\"code\":" << quote(finding.code) << ",\"severity\":\"advisory\"}";
        }
        out << "]}";
    }
    out << "]}";
    return out.str();
}

namespace {

// The EM exporter uses saved fill polygons. A different clip margin alone
// would simulate the same copper. Check the requested ring and its interior.
bool refilled(const KiCadPcb& board, std::string_view layer, std::string_view net, Box box) {
    const auto inner = box.inflated(-kZeroGap * 2);
    const auto probe = Shape::rect(inner.x0, inner.y0, inner.x1, inner.y1);
    const auto c = center(box);
    const std::array<Vec2, 4> rim{{{box.x0, c.y}, {box.x1, c.y}, {c.x, box.y0}, {c.x, box.y1}}};
    bool found = false;
    for (const auto& z : board.zones) {
        if (z.is_keepout || !z.on_layer(layer)) continue;
        // A stale, larger opening also has an empty interior. Require reference
        // copper at the midpoint of each of the four requested sides.
        std::array<bool, 4> contact{};
        for (const auto& fill : z.filled_polygons) {
            if (fill.layer != layer) continue;
            const auto copper = Shape::polygon(fill.pts_um);
            if (dist_shape_shape(probe, copper) <= kZeroGap) return false;
            for (std::size_t i = 0; i < rim.size(); ++i)
                if (dist_point_shape(rim[i], copper) <= kZeroGap) contact[i] = true;
        }
        if (z.net_name != net || !point_in_polygon(c, z.outline_um) ||
            std::find(contact.begin(), contact.end(), false) != contact.end()) continue;
        for (const auto& ring : z.cutouts_um) {
            if (ring.size() != 4) continue;
            const auto bounds = Shape::polygon(ring).bbox();
            if (std::abs(bounds.x0 - box.x0) > kZeroGap || std::abs(bounds.x1 - box.x1) > kZeroGap ||
                std::abs(bounds.y0 - box.y0) > kZeroGap || std::abs(bounds.y1 - box.y1) > kZeroGap) continue;
            bool rectangle = true;
            for (std::size_t i = 0; i < ring.size(); ++i) {
                const auto d = ring[i] - ring[(i + 1) % ring.size()];
                if ((d.x == 0) == (d.y == 0)) rectangle = false;
            }
            if (rectangle) found = true;
        }
    }
    return found;
}

}  // namespace

std::vector<PadCutoutSample> export_pad_cutout_sweep(
    const KiCadPcb& pcb, const Em3dCutout& request, std::string_view reference_net,
    const std::vector<double>& margins_um, const std::function<std::string(Box)>& refill) {
    if (!refill || request.box_um || request.pads.size() != 2 || reference_net.empty() ||
        margins_um.size() < 2 || margins_um.size() > 9)
        throw std::invalid_argument("Invalid pad pair or sweep size");
    double previous = -1;
    for (const double margin : margins_um) {
        if (!(margin >= 0 && margin <= 500 && margin > previous && margin < request.margin_um) ||
            std::round(margin * 1000) / 1000 != margin)
            throw std::invalid_argument("Invalid plane margin or insufficient clip margin");
        previous = margin;
    }
    Box pair;
    std::string side, first_net;
    for (const auto& id : request.pads) {
        const auto* pad = pcb.find_pad(id.reference, id.number);
        if (!pad || id.number.empty() || pad->net_name.empty() || pad->net_name == reference_net ||
            pad->net_name == first_net ||
            (pad->pad_type != "smd" && pad->pad_type != "connect"))
            throw std::invalid_argument("Invalid signal pad");
        if (side.empty()) side = pad->on_layer("F.Cu") ? "F.Cu" : "B.Cu";
        if (!pad->on_layer(side)) throw std::invalid_argument("Signal pads must share an outer layer");
        first_net = pad->net_name;
        pair.add(pad->copper_shape_world().bbox());
    }
    const auto plane = adjacent(pcb, side);
    std::vector<PadCutoutSample> samples;
    for (const double margin : margins_um) {
        // Round a rotated or half-grid pad envelope out to item 558's nm grid.
        const auto upper = [](double um) { return std::ceil((um - kZeroGap) * 1000) / 1000; };
        const auto b = pair.inflated(margin);
        const Box box{-upper(-b.x0), -upper(-b.y0), upper(b.x1), upper(b.y1)};
        const auto bytes = refill(box);
        const auto variant = read_kicad_pcb(bytes);
        for (const auto& id : request.pads) {
            const auto* a = pcb.find_pad(id.reference, id.number);
            const auto* v = variant.find_pad(id.reference, id.number);
            if (!v || !v->on_layer(side) || a->net_name != v->net_name ||
                norm(a->position_um - v->position_um) > kZeroGap || norm(a->size_um - v->size_um) > kZeroGap ||
                a->rotation_deg != v->rotation_deg || a->pad_shape != v->pad_shape)
                throw std::invalid_argument("The signal pads changed during the sweep");
        }
        if (adjacent(variant, side) != plane || !refilled(variant, plane, reference_net, box))
            throw std::invalid_argument("The refilled reference plane does not match the requested opening");
        samples.push_back({margin, export_em3d_cutout(bytes, request)});
    }
    return samples;
}

}  // namespace kr
