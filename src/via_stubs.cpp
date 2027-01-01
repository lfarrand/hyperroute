// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/via_stubs.hpp"
#include "kr/via_spans.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/sexpr.hpp"
#include "board_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

// One interval per adjacent pair of copper centres. A missing permittivity
// affects the electrical length of this interval only.
struct Interval {
    double height = 0;
    std::optional<double> electrical;
};

bool read_intervals(const KiCadStackup& stack, const std::vector<std::string>& names,
                    std::vector<Interval>& intervals) {
    if (!stack.has_stackup || names.size() < 2 || names.size() != stack.copper_layers.size()) return false;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& foil = stack.copper_layers[i];
        if (foil.canonical_name != names[i] || !foil.thickness_um ||
            !std::isfinite(*foil.thickness_um) || *foil.thickness_um <= 0) return false;
        if (i == 0) continue;
        const auto& above = stack.copper_layers[i - 1];
        if (above.stackup_index >= foil.stackup_index) return false;
        double dielectric = 0, optical = 0;
        bool known = true;
        for (const auto* ply : stack.dielectrics_between(names[i - 1], names[i])) {
            if (!ply->thickness_um || !std::isfinite(*ply->thickness_um) || *ply->thickness_um <= 0) return false;
            dielectric += *ply->thickness_um;
            if (!ply->epsilon_r || !std::isfinite(*ply->epsilon_r) || *ply->epsilon_r < 1) known = false;
            else optical += *ply->thickness_um * std::sqrt(*ply->epsilon_r);
        }
        if (dielectric <= 0) return false;
        Interval step;
        step.height = dielectric + (*above.thickness_um + *foil.thickness_um) / 2;
        if (!std::isfinite(step.height)) return false;
        // Extend the delay per unit length of the dielectric over both half foils.
        if (known) step.electrical = step.height * (optical / dielectric);
        intervals.push_back(step);
    }
    return true;
}

Interval span(const std::vector<Interval>& steps, std::size_t a, std::size_t b) {
    Interval result{0, 0};
    for (auto i = std::min(a, b); i < std::max(a, b); ++i) {
        result.height += steps[i].height;
        if (result.electrical && steps[i].electrical) *result.electrical += *steps[i].electrical;
        else result.electrical.reset();
    }
    return result;
}

// Use the same compound pad copper as the insulation audit. A custom pad
// can reach outside its anchor. A missing shape is not evidence of a contact.
std::vector<Shape> stub_pad_shapes(const KiCadPad& pad, const KiCadSExpr* node) {
    if (pad.pad_shape == "trapezoid") {
        const auto* delta = node ? node->find("rect_delta") : nullptr;
        const auto* at = node ? node->find("at") : nullptr;
        if (!delta || delta->size() != 3 || !at || at->size() < 3 ||
            node->find("padstack") || node->find("chamfer") ||
            !std::isfinite(pad.position_um.x) || !std::isfinite(pad.position_um.y) ||
            !std::isfinite(pad.drill_offset_um.x) || !std::isfinite(pad.drill_offset_um.y) ||
            !std::isfinite(pad.rotation_deg) ||
            !(pad.size_um.x > 0) || !(pad.size_um.y > 0) ||
            !std::isfinite(pad.size_um.x) || !std::isfinite(pad.size_um.y)) return {};
        const double dx = delta->number_at(1) * 1000;
        const double dy = delta->number_at(2) * 1000;
        if (!std::isfinite(dx) || !std::isfinite(dy) ||
            (dx != 0 && dy != 0) || std::abs(dx) >= pad.size_um.y || std::abs(dy) >= pad.size_um.x)
            return {};
        // KiCad 10 PAD::GetEffectivePolygon: positive dx narrows the right
        // edge. Positive dy narrows the top edge in the Y-down board frame.
        auto corner = [&](int x, int y) {
            const Vec2 local{x * (pad.size_um.x + y * dy) / 2, y * (pad.size_um.y - x * dx) / 2};
            return pad.position_um + rotate(pad.drill_offset_um + local, -pad.rotation_deg);
        };
        return {Shape::polygon({corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1)})};
    }
    if (pad.pad_shape == "custom") {
        const auto* options = node ? node->find("options") : nullptr;
        const auto* anchor = options ? options->find("anchor") : nullptr;
        if (!anchor || anchor->size() != 2 ||
            (anchor->atom_at(1) != "circle" && anchor->atom_at(1) != "rect")) return {};
        // Reject custom primitive fill modes where the primitive reader
        // differs from KiCad 10 (hollow circles, unfilled rects, zero strokes).
        if (const auto* prims = node->find("primitives")) {
            for (std::size_t i = 1; i < prims->size(); ++i) {
                const auto& item = prims->items[i];
                const auto* fill = item.find("fill");
                std::string mode;
                if (fill) {
                    if (fill->size() != 2) return {};
                    mode = fill->atom_at(1);
                    if (mode != "yes" && mode != "solid" && mode != "no" && mode != "none") return {};
                }
                const bool filled = (mode == "yes" || mode == "solid");
                if (item.head() == "gr_circle" && !filled) return {};
                if (item.head() == "gr_rect" && !fill) return {};
                if ((item.head() == "gr_rect" || item.head() == "gr_poly") && fill && !filled) {
                    const auto* stroke = item.find("stroke");
                    const auto* width = stroke ? stroke->find("width") : item.find("width");
                    if (!width || width->size() < 2 || !(width->number_at(1) > 0)) return {};
                }
            }
        }
    }
    return detail::checked_pad_copper(pad, node);
}

struct PadCopper {
    const KiCadPad* pad;
    std::vector<Shape> shapes;
};

enum class Contact { No, Yes, Unknown };

// Index by net once. Only filled copper can make a zone contact.
struct Copper {
    std::vector<const KiCadSegment*> segments;
    std::vector<const KiCadArc*> arcs;
    std::vector<PadCopper> pads;
    std::vector<const KiCadFilledPolygon*> fills;
    std::vector<const KiCadVia*> vias;
    std::optional<double> limit;

    Contact touches(const KiCadVia& via, const std::string& layer) const {
        const auto p = via.position_um;
        const double r = via.size_um / 2 + 1e-6;
        for (const auto* s : segments)
            if (s->layer == layer && dist_point_segment(p, s->start_um, s->end_um) <= r + s->width_um / 2)
                return Contact::Yes;
        for (const auto* arc : arcs)
            if (arc->layer == layer && arc->distance_um(p) <= r + arc->width_um / 2) return Contact::Yes;
        bool unknown = false;
        for (const auto& pad : pads) {
            if (!pad.pad->on_layer(layer)) continue;
            if (pad.shapes.empty()) unknown = true;
            for (const auto& shape : pad.shapes)
                if (dist_point_shape(p, shape) <= r) return Contact::Yes;
        }
        for (const auto* fill : fills) {
            if (fill->layer != layer || fill->pts_um.size() < 3 ||
                (!fill->bbox_um.empty() && !fill->bbox_um.inflated(r).contains(p))) continue;
            if (point_in_polygon(p, fill->pts_um) || dist_point_polyline_closed(p, fill->pts_um) <= r) return Contact::Yes;
        }
        for (const auto* other : vias)
            if (other != &via && other->spans_layer(layer) && norm(other->position_um - p) <= r + other->size_um / 2)
                return Contact::Yes;
        return unknown ? Contact::Unknown : Contact::No;
    }
};

}  // namespace

std::vector<double> copper_centres_um(const KiCadPcb& pcb) {
    std::vector<Interval> steps;
    if (!read_intervals(pcb.stackup, pcb.copper_layer_names(), steps)) return {};
    std::vector<double> depths{*pcb.stackup.copper_layers.front().thickness_um / 2};
    for (const auto& step : steps) depths.push_back(depths.back() + step.height);
    return depths;
}

ViaStubReport audit_via_stubs(const KiCadPcb& pcb, const KiCadDesignRules* rules, const ViaStubOptions& options) {
    ViaStubReport report;
    report.via_count = pcb.vias.size();
    const auto names = pcb.copper_layer_names();
    std::vector<Interval> steps;
    if (!read_intervals(pcb.stackup, names, steps)) return report;

    std::map<std::string, Copper> nets;
    for (const auto& s : pcb.segments) nets[s.net_name].segments.push_back(&s);
    for (const auto& a : pcb.arcs) nets[a.net_name].arcs.push_back(&a);
    for (const auto& fp : pcb.footprints) {
        // Match by file offset. The reader skips incomplete pad records.
        std::map<std::size_t, const KiCadSExpr*> nodes;
        if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size())
            for (const auto* node : pcb.root.items[fp.top_level_index].find_all("pad"))
                nodes.emplace(node->byte_start, node);
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole") continue;
            const auto node = nodes.find(pad.byte_start);
            auto& pads = nets[pad.net_name].pads;
            try {
                pads.push_back({&pad, stub_pad_shapes(pad, node == nodes.end() ? nullptr : node->second)});
            } catch (const ParseError&) {
                // An invalid optional geometry field must not turn into a rectangular pad.
                pads.push_back({&pad, {}});
            }
        }
    }
    for (const auto& zone : pcb.zones)
        if (!zone.is_keepout)
            for (const auto& fill : zone.filled_polygons) nets[zone.net_name].fills.push_back(&fill);
    for (const auto& v : pcb.vias) nets[v.net_name].vias.push_back(&v);

    auto unmatched = options.class_limits_um;
    for (auto& [net, copper] : nets) {
        if (copper.vias.empty()) continue;
        const auto it = options.net_limits_um.find(net);
        if (it != options.net_limits_um.end()) copper.limit = it->second;
        if (!rules || options.class_limits_um.empty()) continue;
        for (const auto& name : rules->net_classes_for_net(net)) {
            const auto cls = options.class_limits_um.find(name);
            if (cls == options.class_limits_um.end()) continue;
            unmatched.erase(name);
            if (!copper.limit || cls->second < *copper.limit) copper.limit = cls->second;
        }
    }
    for (const auto& entry : unmatched) report.unmatched_classes.push_back(entry.first);

    const auto index = [&](const std::string& name) {
        return static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());
    };
    for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
        const auto& via = pcb.vias[i];
        const auto& net = via.net_name;
        auto reject = [&](const char* reason) { report.unknown.push_back({i, net, reason}); };
        auto first = index(via.start_layer), last = index(via.end_layer);
        if (first > last) std::swap(first, last);
        if (last >= names.size() || first == last || net.empty() || !(via.size_um > 0)) {
            reject("missing net, size or barrel span");
            continue;
        }

        // The KiCad reader removes the entire inclusive drill interval.
        // Its innermost removed layer is the nominal depth datum.
        auto top = first, bottom = last;
        bool drilled_top = false, drilled_bottom = false;
        const bool drilled = !via.backdrill_start_layer.empty() || !via.backdrill_end_layer.empty();
        const auto* node = via.top_level_index < pcb.root.size() ? &pcb.root.items[via.top_level_index] : nullptr;
        const auto* primary = node ? node->find("backdrill") : nullptr;
        if (via.has_tertiary_drill() || (node && node->find("tertiary_drill")) ||
            (primary && primary->find("size"))) {
            if (!node) {
                reject("missing drill record");
                continue;
            }
            try {
                const auto cuts = read_via_cuts(pcb, i);
                drilled_top = cuts.top_cut_end_layer >= 0;
                drilled_bottom = cuts.bottom_cut_end_layer >= 0;
                if (drilled_top) top = cuts.top_cut_end_layer;
                if (drilled_bottom) bottom = cuts.bottom_cut_end_layer;
            } catch (const std::invalid_argument&) {
                reject("invalid back drill");
                continue;
            }
        } else if (drilled) {
            auto a = index(via.backdrill_start_layer), b = index(via.backdrill_end_layer);
            if (a > b) std::swap(a, b);
            if (a == first && b < last) {
                drilled_top = true;
                top = b;
            } else if (b == last && a > first) {
                drilled_bottom = true;
                bottom = a;
            } else {
                reject("invalid back drill");
                continue;
            }
        }

        const auto& copper = nets.at(net);
        auto low = names.size(), high = std::size_t{0};
        auto first_unknown = names.size(), last_unknown = std::size_t{0};
        for (auto j = first; j <= last; ++j) {
            const auto contact = copper.touches(via, names[j]);
            if (contact == Contact::Unknown) {
                first_unknown = std::min(first_unknown, j);
                last_unknown = j;
            } else if (contact == Contact::Yes) {
                low = std::min(low, j);
                high = j;
            }
        }
        if (low > high) {
            reject(first_unknown < names.size() ? "unknown pad copper" : "no copper contact");
            continue;
        }
        if ((drilled_top && low <= top) || (drilled_bottom && high >= bottom)) {
            reject("back drill removes a contact");
            continue;
        }

        const auto limit = copper.limit;
        auto add = [&](std::size_t used, std::size_t end, std::size_t raw, bool cut, const char* side) {
            if (used == end) return;
            ViaStub stub;
            stub.via_index = i;
            stub.net = net;
            stub.side = side;
            stub.contact_layer = names[used];
            stub.end_layer = names[end];
            const auto distance = span(steps, used, end);
            stub.length_um = distance.height;
            if (distance.electrical && std::isfinite(*distance.electrical))
                stub.quarter_wave_ghz = 299792.458 / (4 * *distance.electrical);
            stub.backdrilled = cut;
            auto tolerance = used > end ? options.top_tolerance_um : options.bottom_tolerance_um;
            if (!tolerance) tolerance = options.depth_tolerance_um;
            if (!stub.backdrilled) {
                stub.min_um = stub.max_um = distance.height;
            } else if (tolerance && std::isfinite(*tolerance) && *tolerance >= 0) {
                const double tol = *tolerance;
                stub.min_um = std::max(0.0, distance.height - tol);
                stub.max_um = std::min(span(steps, used, raw).height, distance.height + tol);
                stub.contact_at_risk = distance.height - tol <= *pcb.stackup.copper_layers[used].thickness_um / 2;
            }
            stub.limit_um = limit;
            if (limit) {
                if (!stub.max_um || !std::isfinite(*limit) || *limit < 0) stub.comparison = "unknown";
                else if (*stub.max_um > *limit + 1e-6) {
                    stub.comparison = "exceeded";
                    report.exceeded.push_back(stub);
                } else stub.comparison = "within";
            }
            if (!stub.quarter_wave_ghz || !stub.max_um || stub.contact_at_risk || stub.comparison == "unknown")
                report.attention.push_back(stub);
            report.longest.push_back(std::move(stub));
        };
        // Only a contact beyond the known outer contacts can change an end.
        const bool top_unknown = first_unknown < low;
        const bool bottom_unknown = last_unknown > high;
        if (top_unknown || bottom_unknown) {
            reject(top_unknown && bottom_unknown ? "unknown pad copper at both ends" :
                   top_unknown ? "unknown pad copper at top" : "unknown pad copper at bottom");
        }
        if (!top_unknown) add(low, top, first, drilled_top, "top");
        if (!bottom_unknown) add(high, bottom, last, drilled_bottom, "bottom");
    }
    report.status = report.unknown.empty() && report.attention.empty() && report.unmatched_classes.empty()
                        ? "ok" : "partial";
    report.stub_count = report.longest.size();
    // Preserve file order for ties, with the top end first.
    std::stable_sort(report.longest.begin(), report.longest.end(), [](const ViaStub& a, const ViaStub& b) {
        return a.length_um > b.length_um;
    });
    if (!options.retain_all && report.longest.size() > 10) report.longest.resize(10);
    return report;
}
}  // namespace kr
