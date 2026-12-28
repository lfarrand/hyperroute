// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/block_floorplan.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/teardrops.hpp"
#include "kr/via_spans.hpp"

namespace kr {
namespace {

constexpr double kPoseTolUm = 1e-6;
constexpr double kAngleTolDeg = 1e-6;
constexpr double kBoundaryShrinkUm = 1.0;

std::string to_upper_compact(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (!std::isspace(u)) out += static_cast<char>(std::toupper(u));
    }
    return out;
}

std::pair<std::size_t, std::string> natural_name_key(const std::string& name) {
    return {name.size(), name};
}

bool same_pin_name(const std::string& a, const std::string& b) {
    const auto plain = [](const std::string& s) {
        std::string out;
        for (const char c : to_upper_compact(s)) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-') out += c;
        }
        return out;
    };
    const std::string x = plain(a);
    const std::string y = plain(b);
    if (x.empty() || y.empty()) return x == y;
    return x.find(y) != std::string::npos || y.find(x) != std::string::npos;
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c < 0x20u) {
            static constexpr char kHex[] = "0123456789abcdef";
            out += "\\u00";
            out.push_back(kHex[(c >> 4) & 0xFu]);
            out.push_back(kHex[c & 0xFu]);
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('"');
    return out;
}

void write_num(std::ostringstream& os, double v) {
    if (!std::isfinite(v) || std::abs(v) < 1e-12) v = 0.0;
    os << std::setprecision(12) << v;
}

bool is_valid_box(const FloorplanBox& box) {
    return std::isfinite(box.x0_um) && std::isfinite(box.y0_um) &&
           std::isfinite(box.x1_um) && std::isfinite(box.y1_um) &&
           box.x1_um > box.x0_um && box.y1_um > box.y0_um;
}

Shape shrunk_box_shape(const FloorplanBox& box) {
    const double dx = std::min(kBoundaryShrinkUm, 0.25 * box.width_um());
    const double dy = std::min(kBoundaryShrinkUm, 0.25 * box.height_um());
    return Shape::rect(box.x0_um + dx, box.y0_um + dy, box.x1_um - dx, box.y1_um - dy);
}

bool point_inside_or_on_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return false;
    return point_in_polygon(p, poly) || dist_point_polyline_closed(p, poly) <= kZeroGap;
}

bool box_inside_polygon(const FloorplanBox& box, const std::vector<Vec2>& poly) {
    if (!is_valid_box(box) || poly.size() < 3) return false;
    const double mx = 0.5 * (box.x0_um + box.x1_um);
    const double my = 0.5 * (box.y0_um + box.y1_um);
    const Vec2 samples[9] = {
        {box.x0_um, box.y0_um}, {box.x1_um, box.y0_um},
        {box.x1_um, box.y1_um}, {box.x0_um, box.y1_um},
        {mx, box.y0_um},        {box.x1_um, my},
        {mx, box.y1_um},        {box.x0_um, my},
        {mx, my},
    };
    for (const Vec2& p : samples) {
        if (!point_inside_or_on_polygon(p, poly)) return false;
    }
    for (const Vec2& v : poly) {
        if (v.x > box.x0_um + kZeroGap && v.x < box.x1_um - kZeroGap &&
            v.y > box.y0_um + kZeroGap && v.y < box.y1_um - kZeroGap) {
            return false;
        }
    }
    const Vec2 corners[4] = {
        {box.x0_um, box.y0_um}, {box.x1_um, box.y0_um},
        {box.x1_um, box.y1_um}, {box.x0_um, box.y1_um},
    };
    for (int e = 0; e < 4; ++e) {
        const Vec2 a = corners[e];
        const Vec2 b = corners[(e + 1) % 4];
        for (std::size_t i = 0; i < poly.size(); ++i) {
            const Vec2 c = poly[i];
            const Vec2 d = poly[(i + 1) % poly.size()];
            if (!segments_intersect(a, b, c, d)) continue;
            // Check points near the intersection along the box edge.
            const double dx = b.x - a.x;
            const double dy = b.y - a.y;
            const double denom = dx * (d.y - c.y) - dy * (d.x - c.x);
            if (std::abs(denom) <= 1e-12) continue;
            const double t = ((c.x - a.x) * (d.y - c.y) - (c.y - a.y) * (d.x - c.x)) / denom;
            for (const double dt : {-1e-3, 1e-3}) {
                const double tt = std::clamp(t + dt, 0.0, 1.0);
                const Vec2 probe{a.x + tt * dx, a.y + tt * dy};
                if (!point_inside_or_on_polygon(probe, poly)) return false;
            }
        }
    }
    return true;
}

bool box_inside_box(const FloorplanBox& inner, const FloorplanBox& outer) {
    return inner.x0_um >= outer.x0_um - kZeroGap && inner.x1_um <= outer.x1_um + kZeroGap &&
           inner.y0_um >= outer.y0_um - kZeroGap && inner.y1_um <= outer.y1_um + kZeroGap;
}

bool box_overlaps_polygon(const FloorplanBox& box, const std::vector<Vec2>& poly,
                          const std::vector<std::vector<Vec2>>& cutouts = {}) {
    if (!is_valid_box(box) || poly.size() < 3) return false;
    const Shape rect = shrunk_box_shape(box);
    const Shape target = Shape::polygon(poly, cutouts);
    return dist_shape_shape(rect, target) <= kZeroGap;
}

bool box_overlaps_box(const FloorplanBox& a, const FloorplanBox& b) {
    return a.x0_um < b.x1_um - kZeroGap && a.x1_um > b.x0_um + kZeroGap &&
           a.y0_um < b.y1_um - kZeroGap && a.y1_um > b.y0_um + kZeroGap;
}

bool box_contains_part_courtyard(const FloorplanBox& box, const PlacerPart& part) {
    const Box cy = placer_part_courtyard_world(part);
    return cy.x0 >= box.x0_um - kZeroGap && cy.x1 <= box.x1_um + kZeroGap &&
           cy.y0 >= box.y0_um - kZeroGap && cy.y1 <= box.y1_um + kZeroGap;
}

bool box_overlaps_part_courtyard(const FloorplanBox& box, const PlacerPart& part) {
    const Box cy = placer_part_courtyard_world(part);
    const FloorplanBox part_box{cy.x0, cy.y0, cy.x1, cy.y1};
    return box_overlaps_box(box, part_box);
}

bool keepout_applies_to_block(const PlacerKeepout& ko, const FloorplanBlock& block) {
    if (ko.kind != PlacerKeepoutKind::FootprintForbid &&
        ko.kind != PlacerKeepoutKind::Cutout &&
        ko.kind != PlacerKeepoutKind::Antenna) {
        return false;
    }
    if (ko.kind == PlacerKeepoutKind::Cutout) return true;
    return ko.side == PlacerSidePreference::Any ||
           block.preferred_side == PlacerSidePreference::Any ||
           ko.side == block.preferred_side;
}

std::vector<std::size_t> resolve_block_member_indices(const PlacerBoard& board,
                                                      const FloorplanBlock& block) {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const PlacerPart& p = board.parts[i];
        if (floorplan_block_selects(block, p.ref, p.sheet_name, p.group_names, p.component_classes)) {
            indices.push_back(i);
        }
    }
    std::sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) {
        return board.parts[a].ref < board.parts[b].ref;
    });
    return indices;
}

std::vector<std::string> resolve_block_member_refs(const PlacerBoard& board,
                                                   const FloorplanBlock& block) {
    std::set<std::string> refs;
    for (const std::size_t idx : resolve_block_member_indices(board, block)) {
        if (!board.parts[idx].ref.empty()) refs.insert(board.parts[idx].ref);
    }
    for (const std::string& r : block.refs) {
        if (!r.empty()) refs.insert(r);
    }
    return {refs.begin(), refs.end()};
}

void canonicalize_floorplan(FloorplanSpec& spec) {
    for (FloorplanBlock& b : spec.blocks) {
        std::sort(b.refs.begin(), b.refs.end());
        b.refs.erase(std::unique(b.refs.begin(), b.refs.end()), b.refs.end());
        std::sort(b.ref_globs.begin(), b.ref_globs.end());
        b.ref_globs.erase(std::unique(b.ref_globs.begin(), b.ref_globs.end()), b.ref_globs.end());
        std::sort(b.sheet_names.begin(), b.sheet_names.end());
        b.sheet_names.erase(std::unique(b.sheet_names.begin(), b.sheet_names.end()), b.sheet_names.end());
        std::sort(b.group_names.begin(), b.group_names.end());
        b.group_names.erase(std::unique(b.group_names.begin(), b.group_names.end()), b.group_names.end());
        std::sort(b.component_classes.begin(), b.component_classes.end());
        b.component_classes.erase(std::unique(b.component_classes.begin(), b.component_classes.end()),
                                  b.component_classes.end());
    }
    std::sort(spec.blocks.begin(), spec.blocks.end(),
              [](const FloorplanBlock& a, const FloorplanBlock& b) { return a.name < b.name; });
    std::sort(spec.keep_away.begin(), spec.keep_away.end(),
              [](const FloorplanKeepAway& a, const FloorplanKeepAway& b) {
                  return std::tie(a.block_a, a.block_b, a.min_distance_um, a.hard) <
                         std::tie(b.block_a, b.block_b, b.min_distance_um, b.hard);
              });
    std::sort(spec.adjacency.begin(), spec.adjacency.end(),
              [](const FloorplanAdjacency& a, const FloorplanAdjacency& b) {
                  return std::tie(a.block_a, a.block_b, a.weight, a.max_distance_um) <
                         std::tie(b.block_a, b.block_b, b.weight, b.max_distance_um);
              });
}

FloorplanBlock* find_block_mut(FloorplanSpec& spec, std::string_view name) {
    for (FloorplanBlock& b : spec.blocks) {
        if (b.name == name) return &b;
    }
    return nullptr;
}

const FloorplanBlock* find_block_const(const FloorplanSpec& spec, std::string_view name) {
    for (const FloorplanBlock& b : spec.blocks) {
        if (b.name == name) return &b;
    }
    return nullptr;
}

std::vector<std::size_t> template_pin_pads(const PlacerPart& ic,
                                           const LayoutTemplate& t,
                                           const std::string& number) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < ic.pins.size(); ++i) {
        if (number != kLayoutExposedPad) {
            if (ic.pins[i].name == number) out.push_back(i);
            continue;
        }
        const bool listed = std::any_of(t.pins.begin(), t.pins.end(), [&](const LayoutTemplatePin& p) {
            return p.number == ic.pins[i].name;
        });
        if (!listed) out.push_back(i);
    }
    return out;
}

ReferenceTemplateSource make_template_source(const LayoutTemplate& t) {
    ReferenceTemplateSource src;
    src.mpn = t.mpn;
    src.package = t.package;
    src.device_kind = t.device_kind;
    src.provider = t.provider;
    src.reviewed = t.reviewed;
    src.file = t.file;
    src.title = t.title;
    src.revision = t.revision;
    src.sha256 = t.sha256;
    src.source_url = t.source_url;
    src.figure = t.figure;
    return src;
}

struct PinAuditResult {
    std::vector<ReferencePinMatch> pins;
    std::vector<ReferenceDeviation> pin_deviations;
    std::map<std::string, std::string> pin_nets;
    int hard_pin_errors = 0;
};

PinAuditResult audit_ic_pins_against_template(const PlacerPart& ic,
                                              const LayoutPartFacts& facts,
                                              const LayoutTemplate& t) {
    PinAuditResult out;
    std::set<std::string> unseen_pads;
    for (const PlacerPin& p : ic.pins) unseen_pads.insert(p.name);

    std::map<std::string, std::set<std::string>> name_nets;
    for (const LayoutTemplatePin& tpin : t.pins) {
        ReferencePinMatch row;
        row.pin_number = tpin.number;
        row.template_pin_name = tpin.name;
        row.template_function = tpin.function;

        if (const auto fit = facts.pin_functions.find(tpin.number); fit != facts.pin_functions.end()) {
            row.board_pin_function = fit->second;
        }

        const std::vector<std::size_t> pads = template_pin_pads(ic, t, tpin.number);
        if (tpin.number != kLayoutExposedPad) unseen_pads.erase(tpin.number);
        else {
            for (const std::size_t idx : pads) unseen_pads.erase(ic.pins[idx].name);
        }

        if (pads.empty()) {
            if (tpin.function == "no_connect") {
                row.matched = true;
            } else {
                row.matched = false;
                ++out.hard_pin_errors;
                ReferenceDeviation dev;
                dev.kind = "missing_pad";
                dev.pin_number = tpin.number;
                dev.template_name = tpin.name;
                dev.expected = "pad " + tpin.number + " (" + tpin.name + ")";
                dev.actual = "missing";
                dev.part_ref = ic.ref;
                dev.detail = "Footprint " + ic.ref + " has no pad " + tpin.number + " for " + tpin.name + ".";
                out.pin_deviations.push_back(std::move(dev));
            }
            out.pins.push_back(std::move(row));
            continue;
        }

        bool pin_ok = true;
        std::set<std::string> pad_nets;
        for (const std::size_t idx : pads) {
            if (!ic.pins[idx].net_name.empty()) pad_nets.insert(ic.pins[idx].net_name);
        }
        if (!pad_nets.empty()) row.board_net = *pad_nets.begin();

        if (!row.board_pin_function.empty() && tpin.function != "no_connect" &&
            !same_pin_name(row.board_pin_function, tpin.name)) {
            pin_ok = false;
            ++out.hard_pin_errors;
            ReferenceDeviation dev;
            dev.kind = "pin_function_mismatch";
            dev.pin_number = tpin.number;
            dev.template_name = tpin.name;
            dev.expected = tpin.name;
            dev.actual = row.board_pin_function;
            dev.part_ref = ic.ref;
            dev.detail = "Pad " + tpin.number + " on " + ic.ref + " has function " +
                         row.board_pin_function + ", but the template requires " + tpin.name + ".";
            out.pin_deviations.push_back(std::move(dev));
        }

        if (tpin.function == "supply_in" || tpin.function == "switch" || tpin.function == "output") {
            for (const std::string& net : pad_nets) {
                if (is_canonical_ground_net(net)) {
                    pin_ok = false;
                    ++out.hard_pin_errors;
                    ReferenceDeviation dev;
                    dev.kind = "power_pin_on_ground";
                    dev.pin_number = tpin.number;
                    dev.template_name = tpin.name;
                    dev.expected = "non-ground net";
                    dev.actual = net;
                    dev.part_ref = ic.ref;
                    dev.detail = "Pad " + tpin.number + " (" + tpin.name + ") on " + ic.ref +
                                 " connects to ground net " + net + ".";
                    out.pin_deviations.push_back(std::move(dev));
                }
            }
        } else if (tpin.function == "ground") {
            for (const std::string& net : pad_nets) {
                if (!is_canonical_ground_net(net)) {
                    pin_ok = false;
                    ++out.hard_pin_errors;
                    ReferenceDeviation dev;
                    dev.kind = "ground_pin_off_ground";
                    dev.pin_number = tpin.number;
                    dev.template_name = tpin.name;
                    dev.expected = "ground net";
                    dev.actual = net;
                    dev.part_ref = ic.ref;
                    dev.detail = "Ground pad " + tpin.number + " (" + tpin.name + ") on " + ic.ref +
                                 " connects to non-ground net " + net + ".";
                    out.pin_deviations.push_back(std::move(dev));
                }
            }
        }

        for (const std::string& net : pad_nets) {
            if (tpin.function != "no_connect") name_nets[tpin.name].insert(net);
        }

        row.matched = pin_ok;
        out.pins.push_back(std::move(row));
    }

    // Permit at most one unlisted exposed thermal pad when EP is not listed in the template.
    if (unseen_pads.size() > 1) {
        for (const std::string& extra : unseen_pads) {
            ++out.hard_pin_errors;
            ReferenceDeviation dev;
            dev.kind = "extra_pad";
            dev.pin_number = extra;
            dev.template_name = "";
            dev.expected = "no pad";
            dev.actual = "pad " + extra;
            dev.part_ref = ic.ref;
            dev.detail = "Footprint " + ic.ref + " has extra pad " + extra +
                         " not listed in the template.";
            out.pin_deviations.push_back(std::move(dev));
        }
    }

    for (const auto& [name, nets] : name_nets) {
        if (nets.size() == 1) {
            out.pin_nets.emplace(name, *nets.begin());
        } else if (nets.size() > 1) {
            std::string joined;
            for (const std::string& n : nets) {
                if (!joined.empty()) joined += ", ";
                joined += n;
            }
            ReferenceDeviation dev;
            dev.kind = "split_pin_nets";
            dev.template_name = name;
            dev.expected = "one net";
            dev.actual = joined;
            dev.part_ref = ic.ref;
            dev.detail = "Pads for template pin " + name + " on " + ic.ref +
                         " connect to different nets: " + joined + ".";
            out.pin_deviations.push_back(std::move(dev));
        }
    }
    return out;
}

// Build a routable 2-layer Board from a PlacerBoard when no KiCadPcb is attached.
Board build_router_board_from_placer_board(const PlacerBoard& pb,
                                           double default_width_um,
                                           double default_clearance_um,
                                           double default_via_diameter_um,
                                           double default_via_drill_um) {
    Board b;
    b.name = pb.name.empty() ? "block_floorplan_preview" : pb.name;
    b.default_width = default_width_um;
    b.default_clearance = default_clearance_um;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    if (pb.outline_um.size() >= 3) b.boundaries.push_back(pb.outline_um);
    for (const auto& cut : pb.cutouts_um) {
        if (cut.size() >= 3) {
            b.cutouts.push_back(Shape::polygon(cut));
            Keepout ko;
            ko.kind = Keepout::Kind::All;
            ko.layer = -1;
            ko.shape = Shape::polygon(cut);
            b.keepouts.push_back(std::move(ko));
        }
    }
    for (const PlacerKeepout& pko : pb.keepouts) {
        if (pko.kind != PlacerKeepoutKind::Cutout && pko.kind != PlacerKeepoutKind::Antenna) continue;
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = (pko.side == PlacerSidePreference::Front) ? 0
                   : (pko.side == PlacerSidePreference::Back) ? 1 : -1;
        ko.name = pko.name;
        if (pko.polygon_um.size() >= 3) {
            ko.shape = Shape::polygon(pko.polygon_um, pko.cutouts_um);
        } else {
            ko.shape = Shape::rect(pko.box_um.x0, pko.box_um.y0, pko.box_um.x1, pko.box_um.y1);
        }
        b.keepouts.push_back(std::move(ko));
    }
    ViaPadstack vp;
    vp.name = "via_preview";
    vp.diameter = default_via_diameter_um;
    vp.drill = default_via_drill_um;
    vp.top = 0;
    vp.bot = 1;
    b.vias.push_back(std::move(vp));

    std::set<std::string> net_names;
    for (const PlacerPart& part : pb.parts) {
        for (const PlacerPin& pin : part.pins) {
            if (!pin.net_name.empty()) net_names.insert(pin.net_name);
        }
    }
    std::map<std::string, int> net_index;
    std::map<std::string, double> net_clr;
    for (const PlacerNet& pn : pb.nets) {
        if (pn.min_clearance_um > 0.0) net_clr[pn.name] = pn.min_clearance_um;
    }
    for (const std::string& nn : net_names) {
        Net n;
        n.name = nn;
        n.width = default_width_um;
        n.clearance = default_clearance_um;
        if (const auto it = net_clr.find(nn); it != net_clr.end()) {
            n.clearance = std::max(n.clearance, it->second);
        }
        n.via = 0;
        net_index.emplace(nn, static_cast<int>(b.nets.size()));
        b.nets.push_back(std::move(n));
    }

    for (const PlacerPart& part : pb.parts) {
        for (const PlacerPin& pin : part.pins) {
            Pad pad;
            pad.ref = part.ref;
            pad.pin = pin.name;
            pad.pos = placer_part_pin_world(part, pin);
            const int layer = pin.through_hole ? -1 : (part.side == PlacerSide::Front ? 0 : 1);
            pad.copper.push_back({layer, Shape::circle(pad.pos, std::max(50.0, pin.pad_radius_um))});
            if (!pin.net_name.empty()) {
                const int ni = net_index.at(pin.net_name);
                pad.net = ni;
                b.nets[static_cast<std::size_t>(ni)].pads.push_back(static_cast<int>(b.pads.size()));
            }
            b.pads.push_back(std::move(pad));
        }
    }
    return b;
}

bool net_copper_connected(const Board& b, const RouteResult& r, int ni) {
    struct Item {
        LayerSpan span;
        Shape shape;
        KiCadArc arc;
        int pad = -1;
        bool is_arc = false;
    };
    const auto layer_span = [](int layer) {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };
    std::vector<Item> items;
    const Net& net = b.nets[static_cast<std::size_t>(ni)];
    int onboard_pads = 0;
    for (std::size_t k = 0; k < net.pads.size(); ++k) {
        const Pad& pad = b.pads[static_cast<std::size_t>(net.pads[k])];
        if (b.pad_place(pad) != PadPlace::OnBoard) continue;
        ++onboard_pads;
        for (const auto& cs : pad.copper) {
            items.push_back({layer_span(cs.layer), cs.shape, {}, static_cast<int>(k), false});
        }
    }
    if (onboard_pads < 2) return true;

    const NetRoute& rn = r.nets[static_cast<std::size_t>(ni)];
    for (const auto& w : rn.wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            items.push_back(
                {layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), {}, -1, false});
        }
    }
    for (const auto& a : rn.arcs) {
        KiCadArc ka;
        ka.start_um = a.start;
        ka.mid_um = a.mid;
        ka.end_um = a.end;
        ka.width_um = a.width;
        items.push_back({layer_span(a.layer), {}, ka, -1, true});
    }
    for (const auto& v : rn.vias) {
        const ViaPadstack& vp = b.vias[static_cast<std::size_t>(v.padstack)];
        items.push_back({effective_via_span(b, vp), Shape::circle(v.pos, vp.diameter * 0.5), {}, -1, false});
    }

    std::vector<int> up(items.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int i) {
        return up[static_cast<std::size_t>(i)] == i
                   ? i
                   : up[static_cast<std::size_t>(i)] = find(up[static_cast<std::size_t>(i)]);
    };

    std::vector<int> first_shape(net.pads.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const int p = items[i].pad;
        if (p < 0) continue;
        if (first_shape[static_cast<std::size_t>(p)] < 0) {
            first_shape[static_cast<std::size_t>(p)] = static_cast<int>(i);
        } else {
            up[static_cast<std::size_t>(find(static_cast<int>(i)))] =
                find(first_shape[static_cast<std::size_t>(p)]);
        }
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            const Item& a = items[i];
            const Item& c = items[j];
            if (!spans_overlap(a.span, c.span)) continue;
            bool connected = false;
            if (a.is_arc && c.is_arc) {
                connected = std::max(0.0, a.arc.arc_distance_um(c.arc) -
                                              0.5 * (a.arc.width_um + c.arc.width_um)) <= kZeroGap;
            } else if (a.is_arc) {
                connected = std::max(0.0, a.arc.distance_to_shape_um(c.shape) - a.arc.width_um * 0.5) <= kZeroGap;
            } else if (c.is_arc) {
                connected = std::max(0.0, c.arc.distance_to_shape_um(a.shape) - c.arc.width_um * 0.5) <= kZeroGap;
            } else {
                connected = shapes_connect(a.shape, c.shape);
            }
            if (connected) {
                up[static_cast<std::size_t>(find(static_cast<int>(i)))] = find(static_cast<int>(j));
            }
        }
    }

    int root = -1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const int f = find(static_cast<int>(i));
        if (root < 0) root = f;
        if (f != root) return false;
    }
    return true;
}

BlockRoutePreviewSummary summarize_route_result(const Board& rboard,
                                                const RouteResult& rres,
                                                const RouterOptions& ropt) {
    const std::vector<Violation> viols = verify_routes(rboard, rres, ropt);
    BlockRoutePreviewSummary sum;
    sum.ran = true;
    sum.total_connections = rres.connections;
    sum.routed_connections = rres.connections_routed;
    sum.unrouted_connections = std::max(0, rres.connections - rres.connections_routed);
    sum.verifier_violations = static_cast<int>(viols.size());

    int total_vias = 0;
    double total_len_um = 0.0;
    for (const NetRoute& nr : rres.nets) {
        total_vias += static_cast<int>(nr.vias.size());
        for (const auto& w : nr.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                total_len_um += norm(w.pts[k + 1] - w.pts[k]);
            }
        }
        for (const auto& a : nr.arcs) {
            total_len_um += norm(a.mid - a.start) + norm(a.end - a.mid);
        }
    }
    sum.vias = total_vias;
    sum.total_length_mm = total_len_um / 1000.0;

    for (std::size_t ni = 0; ni < rboard.nets.size(); ++ni) {
        if (!net_copper_connected(rboard, rres, static_cast<int>(ni))) {
            sum.disconnected_nets.push_back(rboard.nets[ni].name);
        }
    }
    std::sort(sum.disconnected_nets.begin(), sum.disconnected_nets.end());
    sum.all_nets_copper_connected = sum.disconnected_nets.empty();
    sum.passed = (sum.verifier_violations == 0) &&
                 (sum.unrouted_connections == 0) &&
                 sum.all_nets_copper_connected;
    return sum;
}

bool check_box_legality(const PlacerBoard& board,
                        const FloorplanSpec& spec,
                        const FloorplanBlock& block,
                        const FloorplanBox& box_um,
                        bool as_hard_fence,
                        BlockEditResult& result) {
    if (!is_valid_box(box_um)) {
        result.error = "Block box must have finite positive width and height.";
        result.diagnostics.push_back(
            {"invalid_box", block.name, "", result.error, true, false});
        return false;
    }

    bool hard_ok = true;
    if (board.has_valid_outline() && !box_inside_polygon(box_um, board.outline_um)) {
        hard_ok = false;
        result.diagnostics.push_back(
            {"outside_outline", block.name, "",
             "Block box extends outside the board outline.", true, false});
    }

    for (std::size_t ci = 0; ci < board.cutouts_um.size(); ++ci) {
        if (box_overlaps_polygon(box_um, board.cutouts_um[ci])) {
            hard_ok = false;
            result.diagnostics.push_back(
                {"cutout_overlap", block.name, "",
                 "Block box overlaps board cutout " + std::to_string(ci) + ".", true, false});
        }
    }

    for (const PlacerKeepout& ko : board.keepouts) {
        if (!keepout_applies_to_block(ko, block)) continue;
        bool hit = false;
        if (ko.polygon_um.size() >= 3) {
            hit = box_overlaps_polygon(box_um, ko.polygon_um, ko.cutouts_um);
        } else if (!ko.box_um.empty()) {
            const FloorplanBox kb{ko.box_um.x0, ko.box_um.y0, ko.box_um.x1, ko.box_um.y1};
            hit = box_overlaps_box(box_um, kb);
        }
        if (hit) {
            hard_ok = false;
            const std::string code = (ko.kind == PlacerKeepoutKind::Cutout)
                                         ? "cutout_overlap"
                                         : "keepout_overlap";
            const std::string label = ko.name.empty() ? "unnamed keepout" : ko.name;
            result.diagnostics.push_back(
                {code, block.name, "",
                 "Block box overlaps keepout area " + label + ".", true, false});
        }
    }

    // Respect KiCad placement rule areas that apply as hard fences.
    const std::vector<std::size_t> members = resolve_block_member_indices(board, block);
    std::set<std::size_t> member_set(members.begin(), members.end());

    if (block.from_rule_area) {
        if (block.hard_fence_um && !box_inside_box(box_um, *block.hard_fence_um)) {
            hard_ok = false;
            result.diagnostics.push_back(
                {"rule_area_conflict", block.name, "",
                 "Block box leaves its placement rule area.", true, false});
        }
        if (block.hard_fence_polygon_um.size() >= 3 &&
            !box_inside_polygon(box_um, block.hard_fence_polygon_um)) {
            hard_ok = false;
            result.diagnostics.push_back(
                {"rule_area_conflict", block.name, "",
                 "Block box leaves its placement rule area polygon.", true, false});
        }
    }
    for (const FloorplanBlock& other : spec.blocks) {
        if (other.name == block.name || !other.from_rule_area) continue;
        if (!other.hard_fence_um && other.hard_fence_polygon_um.size() < 3) continue;
        const std::vector<std::size_t> other_members = resolve_block_member_indices(board, other);
        bool shared = false;
        for (const std::size_t idx : other_members) {
            if (member_set.contains(idx)) {
                shared = true;
                break;
            }
        }
        if (!shared) continue;
        if (other.hard_fence_um && !box_inside_box(box_um, *other.hard_fence_um)) {
            hard_ok = false;
            result.diagnostics.push_back(
                {"rule_area_conflict", block.name, "",
                 "Block box leaves hard placement rule area " + other.name + ".", true, false});
        }
        if (other.hard_fence_polygon_um.size() >= 3 &&
            !box_inside_polygon(box_um, other.hard_fence_polygon_um)) {
            hard_ok = false;
            result.diagnostics.push_back(
                {"rule_area_conflict", block.name, "",
                 "Block box leaves hard placement rule area " + other.name + ".", true, false});
        }
    }

    // Locked parts never move. Hard fences must contain locked members and stay clear of
    // locked foreign parts when exclusive. Soft target boxes record an advisory notice.
    for (const std::size_t idx : members) {
        const PlacerPart& p = board.parts[idx];
        if (!p.locked) continue;
        result.locked_parts_preserved.push_back(p.ref);
        if (!box_contains_part_courtyard(box_um, p)) {
            if (as_hard_fence) {
                hard_ok = false;
                result.diagnostics.push_back(
                    {"locked_part_outside_hard_fence", block.name, p.ref,
                     "Hard fence cannot exclude locked part " + p.ref + ".", true, false});
            } else {
                result.diagnostics.push_back(
                    {"locked_part_stays_fixed", block.name, p.ref,
                     "Locked part " + p.ref + " stays at its fixed position and does not move into the block box.",
                     false, true});
            }
        }
    }

    if (as_hard_fence && block.hard_fence_exclusive) {
        for (std::size_t i = 0; i < board.parts.size(); ++i) {
            if (member_set.contains(i)) continue;
            const PlacerPart& p = board.parts[i];
            if (!p.locked) continue;
            if (box_overlaps_part_courtyard(box_um, p)) {
                hard_ok = false;
                result.diagnostics.push_back(
                    {"locked_foreign_part_inside_hard_fence", block.name, p.ref,
                     "Exclusive hard fence overlaps locked non-member part " + p.ref + ".", true, false});
            }
        }
    }

    std::sort(result.locked_parts_preserved.begin(), result.locked_parts_preserved.end());
    result.locked_parts_preserved.erase(
        std::unique(result.locked_parts_preserved.begin(), result.locked_parts_preserved.end()),
        result.locked_parts_preserved.end());

    if (!hard_ok && result.error.empty()) {
        for (const auto& d : result.diagnostics) {
            if (d.hard_violation) {
                result.error = d.detail;
                break;
            }
        }
    }
    return hard_ok;
}

FloorplanBox default_box_for_block(const PlacerBoard& board,
                                   const FloorplanBlock& block,
                                   const BlockAreaEstimate& est) {
    const double w = std::max(2000.0, est.suggested_width_um);
    const double h = std::max(2000.0, est.suggested_height_um);
    const Box ob = board.has_valid_outline() ? board.outline_bbox() : Box{0.0, 0.0, w * 2.0, h * 2.0};
    double cx = 0.5 * (ob.x0 + ob.x1);
    double cy = 0.5 * (ob.y0 + ob.y1);
    const std::vector<std::size_t> members = resolve_block_member_indices(board, block);
    int locked_n = 0;
    double lx = 0.0;
    double ly = 0.0;
    for (const std::size_t idx : members) {
        if (board.parts[idx].locked) {
            lx += board.parts[idx].pos_um.x;
            ly += board.parts[idx].pos_um.y;
            ++locked_n;
        }
    }
    if (locked_n > 0) {
        cx = lx / static_cast<double>(locked_n);
        cy = ly / static_cast<double>(locked_n);
    }
    const double bw = std::min(w, std::max(1000.0, ob.x1 - ob.x0));
    const double bh = std::min(h, std::max(1000.0, ob.y1 - ob.y0));
    const double x0 = std::clamp(cx - 0.5 * bw, ob.x0, ob.x1 - bw);
    const double y0 = std::clamp(cy - 0.5 * bh, ob.y0, ob.y1 - bh);
    return {x0, y0, x0 + bw, y0 + bh};
}

}  // namespace

// ---------------------------------------------------------------------------
// Advisory block area and shape estimate
// ---------------------------------------------------------------------------

BlockAreaEstimate estimate_block_area(const PlacerBoard& board,
                                      const FloorplanBlock& block,
                                      const BlockEstimateOptions& options) {
    BlockAreaEstimate est;
    est.block_name = block.name;
    est.estimate_only = true;
    est.enforces_hard_constraint = false;

    const double gap = std::max(0.0, options.courtyard_gap_um);
    const double pitch = std::max(50.0, options.trace_pitch_um);
    const double trace_ratio = std::max(0.0, options.trace_allowance_ratio);
    const double aspect = (options.target_aspect_ratio > 0.1 && std::isfinite(options.target_aspect_ratio))
                              ? options.target_aspect_ratio
                              : 1.25;

    const std::vector<std::size_t> members = resolve_block_member_indices(board, block);
    std::set<std::size_t> member_set(members.begin(), members.end());

    // Map every net on the board to whether it touches inside and/or outside parts.
    std::map<std::string, std::pair<int, int>> net_counts;  // (inside_parts, outside_parts)
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const bool inside = member_set.contains(i);
        std::set<std::string> part_nets;
        for (const PlacerPin& pin : board.parts[i].pins) {
            if (!pin.net_name.empty()) part_nets.insert(pin.net_name);
        }
        for (const std::string& nn : part_nets) {
            if (inside) ++net_counts[nn].first;
            else ++net_counts[nn].second;
        }
    }
    for (const auto& [nn, counts] : net_counts) {
        (void)nn;
        if (counts.first == 0) continue;
        if (counts.first >= 2 && counts.second == 0) ++est.internal_net_count;
        else if (counts.second > 0) ++est.boundary_net_count;
    }

    for (const std::size_t idx : members) {
        const PlacerPart& part = board.parts[idx];
        ++est.member_count;
        if (part.locked) ++est.locked_member_count;

        const Box cy = placer_part_courtyard_world(part);
        const double pw = std::max(0.0, cy.x1 - cy.x0);
        const double ph = std::max(0.0, cy.y1 - cy.y0);
        const double raw_area = pw * ph;
        const double padded_area = (pw + gap) * (ph + gap);

        est.courtyard_area_um2 += raw_area;
        est.gap_area_um2 += (padded_area - raw_area);
        est.min_member_width_um = std::max(est.min_member_width_um, pw + gap);
        est.min_member_height_um = std::max(est.min_member_height_um, ph + gap);

        for (const PlacerPin& pin : part.pins) {
            if (!pin.net_name.empty()) ++est.connected_pad_count;
        }
    }

    // Space for traces scales with member area, connected pads, and signal channels.
    const double base_area = est.courtyard_area_um2 + est.gap_area_um2;
    const double per_pad_trace_um2 = static_cast<double>(est.connected_pad_count) * pitch * pitch;
    const double per_net_channel_um2 =
        static_cast<double>(est.internal_net_count + est.boundary_net_count) * (2.0 * pitch * pitch);
    est.trace_allowance_um2 = base_area * trace_ratio + per_pad_trace_um2 + per_net_channel_um2;
    est.total_estimated_area_um2 = base_area + est.trace_allowance_um2;

    if (est.total_estimated_area_um2 > 0.0) {
        double w = std::sqrt(est.total_estimated_area_um2 * aspect);
        double h = est.total_estimated_area_um2 / std::max(1.0, w);
        if (w < est.min_member_width_um) {
            w = est.min_member_width_um;
            h = std::max(est.min_member_height_um, est.total_estimated_area_um2 / std::max(1.0, w));
        }
        if (h < est.min_member_height_um) {
            h = est.min_member_height_um;
            w = std::max(est.min_member_width_um, est.total_estimated_area_um2 / std::max(1.0, h));
        }
        est.suggested_width_um = w;
        est.suggested_height_um = h;
        est.suggested_aspect_ratio = (h > 0.0) ? (w / h) : 1.0;
    }

    const std::optional<FloorplanBox> assigned =
        block.hard_fence_um.has_value() ? block.hard_fence_um : block.target_box_um;
    if (assigned.has_value() && is_valid_box(*assigned)) {
        const double area = assigned->area_um2();
        est.assigned_area_um2 = area;
        if (area > 0.0) est.utilization_ratio = est.total_estimated_area_um2 / area;

        const bool area_short = est.total_estimated_area_um2 > area + kZeroGap;
        const bool width_short = assigned->width_um() + kZeroGap < est.min_member_width_um;
        const bool height_short = assigned->height_um() + kZeroGap < est.min_member_height_um;
        if (area_short || width_short || height_short) {
            est.undersized = true;
            std::ostringstream reason;
            reason.imbue(std::locale::classic());
            reason << std::fixed << std::setprecision(2);
            reason << "Advisory: block " << block.name << " box ("
                   << (assigned->width_um() / 1000.0) << " mm x "
                   << (assigned->height_um() / 1000.0) << " mm, "
                   << (area / 1e6) << " mm^2) is smaller than estimated requirement ("
                   << (est.total_estimated_area_um2 / 1e6) << " mm^2; minimum span "
                   << (est.min_member_width_um / 1000.0) << " mm x "
                   << (est.min_member_height_um / 1000.0) << " mm).";
            est.undersized_reason = reason.str();
        }
    }

    est.notes.push_back(
        "Advisory estimate only. This area and shape estimate is not a hard placement constraint.");
    return est;
}

// ---------------------------------------------------------------------------
// Item 388 manufacturer reference-circuit matcher
// ---------------------------------------------------------------------------

const char* reference_match_status_name(ReferenceMatchStatus status) {
    switch (status) {
        case ReferenceMatchStatus::Matched: return "matched";
        case ReferenceMatchStatus::Partial: return "partial";
        case ReferenceMatchStatus::PinMapMismatch: return "pin_map_mismatch";
        case ReferenceMatchStatus::Ambiguous: return "ambiguous";
    }
    return "pin_map_mismatch";
}

ReferenceMatchReport match_reference_circuits(const PlacerBoard& board,
                                              const std::vector<LayoutPartFacts>& facts,
                                              const std::vector<LayoutTemplate>& templates) {
    ReferenceMatchReport report;
    report.accepted_layout_plan.enabled = true;

    std::map<std::string, LayoutPartFacts> facts_by_ref;
    for (const LayoutPartFacts& f : facts) facts_by_ref.emplace(f.ref, f);

    std::map<std::string, int> ref_counts;
    std::vector<const PlacerPart*> ordered_parts;
    ordered_parts.reserve(board.parts.size());
    for (const PlacerPart& p : board.parts) {
        ++ref_counts[p.ref];
        ordered_parts.push_back(&p);
    }
    std::sort(ordered_parts.begin(), ordered_parts.end(), [](const PlacerPart* a, const PlacerPart* b) {
        return natural_name_key(a->ref) < natural_name_key(b->ref);
    });

    for (const PlacerPart* ic : ordered_parts) {
        if (ic->ref.empty() || ref_counts[ic->ref] > 1) continue;
        const auto fit = facts_by_ref.find(ic->ref);
        if (fit == facts_by_ref.end() || !fit->second.fitted) continue;

        const std::string& part_name = fit->second.mpn.empty() ? fit->second.value : fit->second.mpn;
        if (part_name.empty()) continue;

        struct CandidateEval {
            const LayoutTemplate* tmpl = nullptr;
            PinAuditResult audit;
            bool exact_mpn = false;
        };
        std::vector<CandidateEval> candidates;
        for (const LayoutTemplate& t : templates) {
            if (!layout_part_number_matches(t.mpn, part_name)) continue;
            CandidateEval eval;
            eval.tmpl = &t;
            eval.exact_mpn = (to_upper_compact(t.mpn) == to_upper_compact(part_name));
            eval.audit = audit_ic_pins_against_template(*ic, fit->second, t);
            candidates.push_back(std::move(eval));
        }
        if (candidates.empty()) continue;

        std::vector<const CandidateEval*> clean;
        for (const auto& c : candidates) {
            if (c.audit.hard_pin_errors == 0) clean.push_back(&c);
        }
        if (clean.size() > 1) {
            std::vector<const CandidateEval*> exact_clean;
            for (const auto* c : clean) {
                if (c->exact_mpn) exact_clean.push_back(c);
            }
            if (exact_clean.size() == 1) clean = exact_clean;
        }

        ReferenceCircuitMatch entry;
        entry.ic_ref = ic->ref;

        if (clean.empty()) {
            // Every matching MPN template has pin-map errors. Never accept a wrong pin map.
            const auto best = std::min_element(
                candidates.begin(), candidates.end(),
                [](const CandidateEval& a, const CandidateEval& b) {
                    return std::tuple(!a.exact_mpn, a.audit.hard_pin_errors, a.tmpl->mpn, a.tmpl->package) <
                           std::tuple(!b.exact_mpn, b.audit.hard_pin_errors, b.tmpl->mpn, b.tmpl->package);
                });
            entry.status = ReferenceMatchStatus::PinMapMismatch;
            entry.accepted_for_placement = false;
            entry.source = make_template_source(*best->tmpl);
            entry.pins = best->audit.pins;
            entry.matched_nets = best->audit.pin_nets;
            entry.deviations = best->audit.pin_deviations;
            entry.summary = "Rejected template " + best->tmpl->mpn + " for " + ic->ref +
                            ": " + std::to_string(best->audit.hard_pin_errors) + " pin map error(s).";
            report.matches.push_back(std::move(entry));
            continue;
        }

        if (clean.size() > 1) {
            entry.status = ReferenceMatchStatus::Ambiguous;
            entry.accepted_for_placement = false;
            entry.source = make_template_source(*clean.front()->tmpl);
            std::string names;
            for (const auto* c : clean) {
                if (!names.empty()) names += ", ";
                names += c->tmpl->mpn + (c->tmpl->package.empty() ? "" : "/" + c->tmpl->package);
            }
            ReferenceDeviation dev;
            dev.kind = "ambiguous_template";
            dev.part_ref = ic->ref;
            dev.expected = "one template";
            dev.actual = names;
            dev.detail = "More than one reference template matches " + ic->ref + ": " + names + ".";
            entry.deviations.push_back(std::move(dev));
            entry.summary = "More than one template matches " + ic->ref + ": " + names + ".";
            report.matches.push_back(std::move(entry));
            continue;
        }

        // Exactly one pin-clean template matched this IC. Run Item 388 net and supporting-part match.
        const CandidateEval& chosen = *clean.front();
        entry.source = make_template_source(*chosen.tmpl);
        entry.pins = chosen.audit.pins;
        entry.deviations = chosen.audit.pin_deviations;

        const LayoutPlan sub_plan = build_layout_plan(board, facts, {*chosen.tmpl});
        const LayoutIcMatch* ic_match = nullptr;
        for (const LayoutIcMatch& m : sub_plan.matches) {
            if (m.ic_ref == ic->ref) {
                ic_match = &m;
                break;
            }
        }

        if (ic_match == nullptr || ic_match->state == LayoutMatchState::PinMismatch) {
            entry.status = ReferenceMatchStatus::PinMapMismatch;
            entry.accepted_for_placement = false;
            entry.matched_nets = chosen.audit.pin_nets;
            if (ic_match != nullptr && !ic_match->reason.empty()) {
                ReferenceDeviation dev;
                dev.kind = "pin_net_conflict";
                dev.part_ref = ic->ref;
                dev.detail = ic_match->reason;
                entry.deviations.push_back(std::move(dev));
            }
            entry.summary = "Rejected template " + chosen.tmpl->mpn + " for " + ic->ref + ".";
            report.matches.push_back(std::move(entry));
            continue;
        }

        entry.matched_nets = ic_match->nets;
        entry.notes = ic_match->notes;

        int missing_parts = 0;
        for (std::size_t pi = 0; pi < chosen.tmpl->parts.size(); ++pi) {
            const LayoutTemplatePart& tp = chosen.tmpl->parts[pi];
            ReferencePartMatch pm;
            pm.id = tp.id;
            pm.role = tp.role;
            pm.kind = tp.kind;
            if (pi < ic_match->parts.size()) {
                pm.board_ref = ic_match->parts[pi].ref;
                pm.alternatives = ic_match->parts[pi].alternatives;
                pm.reason = ic_match->parts[pi].reason;
                pm.matched = !pm.board_ref.empty();
            }
            if (!pm.matched) {
                ++missing_parts;
                ReferenceDeviation dev;
                dev.kind = (pm.reason.find("more than one") != std::string::npos)
                               ? "ambiguous_supporting_part"
                               : "missing_supporting_part";
                dev.template_name = tp.id;
                dev.expected = tp.kind;
                dev.actual = "unmatched";
                dev.part_ref = ic->ref;
                dev.detail = pm.reason.empty()
                                 ? ("Supporting part " + tp.id + " (" + tp.kind + ") was not found on the board.")
                                 : pm.reason;
                entry.deviations.push_back(std::move(dev));
            }
            entry.parts.push_back(std::move(pm));
        }

        std::vector<LayoutTarget> ic_targets;
        for (const LayoutTarget& tgt : sub_plan.targets) {
            if (tgt.ic_ref == ic->ref) ic_targets.push_back(tgt);
        }

        if (missing_parts == 0 && entry.deviations.empty()) {
            entry.status = ReferenceMatchStatus::Matched;
            entry.accepted_for_placement = true;
            entry.summary = "Matched template " + chosen.tmpl->mpn + " on " + ic->ref +
                            " (" + std::to_string(entry.parts.size()) + " supporting part(s)).";
        } else {
            entry.status = ReferenceMatchStatus::Partial;
            entry.accepted_for_placement = !ic_targets.empty();
            entry.summary = "Partial match of template " + chosen.tmpl->mpn + " on " + ic->ref +
                            ": " + std::to_string(entry.deviations.size()) + " deviation(s).";
        }

        if (entry.accepted_for_placement) {
            report.accepted_layout_plan.matches.push_back(*ic_match);
            for (const LayoutTarget& tgt : ic_targets) {
                report.accepted_layout_plan.targets.push_back(tgt);
            }
        }
        report.matches.push_back(std::move(entry));
    }

    return report;
}

// ---------------------------------------------------------------------------
// BlockFloorplanSession implementation
// ---------------------------------------------------------------------------

BlockFloorplanSession BlockFloorplanSession::from_kicad_pcb(const KiCadPcb& pcb,
                                                            const KiCadDesignRules* rules) {
    BlockFloorplanSession s;
    s.base_pcb_ = pcb;
    s.base_placement_ = extract_placement_board(pcb);
    if (rules != nullptr) s.design_rules_ = *rules;
    s.base_board_ = build_placer_board_from_placement(*s.base_placement_, *s.base_pcb_, rules, nullptr);
    s.part_facts_ = layout_part_facts(*s.base_pcb_, *s.base_placement_);
    return s;
}

BlockFloorplanSession BlockFloorplanSession::from_kicad_pcb_text(std::string_view pcb_text,
                                                                 const KiCadDesignRules* rules) {
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    return from_kicad_pcb(pcb, rules);
}

BlockFloorplanSession BlockFloorplanSession::from_placer_board(const PlacerBoard& board,
                                                               std::vector<LayoutPartFacts> facts) {
    BlockFloorplanSession s;
    s.base_board_ = board;
    s.part_facts_ = std::move(facts);
    return s;
}

bool BlockFloorplanSession::load_floorplan_json(std::string_view json_text, std::string* error) {
    FloorplanSpec parsed;
    if (!parse_floorplan_json(json_text, parsed, error)) return false;
    return load_floorplan_spec(parsed, error);
}

bool BlockFloorplanSession::load_floorplan_spec(const FloorplanSpec& spec, std::string* error) {
    if (!validate_floorplan(spec, error)) return false;
    FloorplanSpec normalized = spec;
    canonicalize_floorplan(normalized);
    committed_floorplan_ = normalized;
    draft_floorplan_ = std::move(normalized);
    pending_preview_.reset();
    return true;
}

bool BlockFloorplanSession::reload_floorplan_json(std::string_view json_text, std::string* error) {
    return load_floorplan_json(json_text, error);
}

bool BlockFloorplanSession::load_inferred_from_board(const PlaceRouteLoopOptions& options,
                                                     std::string* error) {
    if (!base_pcb_.has_value()) {
        if (error) *error = "No KiCad PCB is attached to this floorplan session.";
        return false;
    }
    const FloorplanExportResult exp = export_floorplan(*base_pcb_, options);
    if (!exp.ok) {
        if (error) *error = exp.error.empty() ? "Floorplan export failed." : exp.error;
        return false;
    }
    return load_floorplan_json(exp.json, error);
}

std::string BlockFloorplanSession::save_floorplan_json(bool use_draft) const {
    FloorplanSpec out = use_draft ? draft_floorplan_ : committed_floorplan_;
    // Clear internal non-schema plans and never store advisory estimates in FloorplanSpec.
    out.decoupling = DecouplingPlan{};
    out.layout = LayoutPlan{};
    canonicalize_floorplan(out);
    return format_floorplan_json(out);
}

BlockEditResult BlockFloorplanSession::split_block(std::string_view source_block_name,
                                                   std::string_view new_block_name,
                                                   const std::vector<std::string>& moved_refs,
                                                   std::string_view new_domain) {
    BlockEditResult res;
    if (new_block_name.empty()) {
        res.error = "New block name must not be empty.";
        res.diagnostics.push_back({"invalid_block_name", std::string(source_block_name), "", res.error, true, false});
        return res;
    }
    if (find_block_const(draft_floorplan_, new_block_name) != nullptr) {
        res.error = "Block '" + std::string(new_block_name) + "' already exists.";
        res.diagnostics.push_back({"duplicate_block_name", std::string(new_block_name), "", res.error, true, false});
        return res;
    }
    FloorplanBlock* src = find_block_mut(draft_floorplan_, source_block_name);
    if (src == nullptr) {
        res.error = "Source block '" + std::string(source_block_name) + "' was not found.";
        res.diagnostics.push_back({"unknown_block", std::string(source_block_name), "", res.error, true, false});
        return res;
    }

    const std::vector<std::string> current_refs = resolve_block_member_refs(base_board_, *src);
    std::set<std::string> current_set(current_refs.begin(), current_refs.end());
    std::set<std::string> move_set;
    for (const std::string& r : moved_refs) {
        if (!current_set.contains(r)) {
            res.error = "Part '" + r + "' is not a member of block '" + std::string(source_block_name) + "'.";
            res.diagnostics.push_back({"unknown_member", std::string(source_block_name), r, res.error, true, false});
            return res;
        }
        move_set.insert(r);
    }
    if (move_set.empty()) {
        res.error = "Select at least one part to move into the new block.";
        res.diagnostics.push_back({"empty_split", std::string(source_block_name), "", res.error, true, false});
        return res;
    }
    if (move_set.size() >= current_set.size()) {
        res.error = "Split must leave at least one part in the source block.";
        res.diagnostics.push_back({"empty_source_block", std::string(source_block_name), "", res.error, true, false});
        return res;
    }

    std::vector<std::string> kept_refs;
    for (const std::string& r : current_set) {
        if (!move_set.contains(r)) kept_refs.push_back(r);
    }

    FloorplanBlock created;
    created.name = std::string(new_block_name);
    created.domain = new_domain.empty() ? src->domain : std::string(new_domain);
    created.refs.assign(move_set.begin(), move_set.end());
    created.cohesion_weight = src->cohesion_weight;
    created.region_weight = src->region_weight;
    created.preferred_side = src->preferred_side;
    created.source = "user";

    // Write explicit references so selectors cannot pull split parts back on reload.
    src->refs = std::move(kept_refs);
    src->ref_globs.clear();
    src->sheet_names.clear();
    src->group_names.clear();
    src->component_classes.clear();
    src->source = "user";

    draft_floorplan_.blocks.push_back(std::move(created));
    canonicalize_floorplan(draft_floorplan_);
    pending_preview_.reset();

    const FloorplanBlock* saved_new = find_block_const(draft_floorplan_, new_block_name);
    if (saved_new != nullptr) {
        res.estimate = estimate_block_area(base_board_, *saved_new);
        res.undersized = res.estimate->undersized;
    }
    for (const std::size_t idx : resolve_block_member_indices(base_board_, *find_block_const(draft_floorplan_, source_block_name))) {
        if (base_board_.parts[idx].locked) res.locked_parts_preserved.push_back(base_board_.parts[idx].ref);
    }
    if (saved_new != nullptr) {
        for (const std::size_t idx : resolve_block_member_indices(base_board_, *saved_new)) {
            if (base_board_.parts[idx].locked) res.locked_parts_preserved.push_back(base_board_.parts[idx].ref);
        }
    }
    std::sort(res.locked_parts_preserved.begin(), res.locked_parts_preserved.end());
    res.ok = true;
    return res;
}

BlockEditResult BlockFloorplanSession::join_blocks(const std::vector<std::string>& source_block_names,
                                                   std::string_view joined_name,
                                                   std::string_view joined_domain) {
    BlockEditResult res;
    if (joined_name.empty()) {
        res.error = "Joined block name must not be empty.";
        res.diagnostics.push_back({"invalid_block_name", "", "", res.error, true, false});
        return res;
    }

    std::set<std::string> source_set(source_block_names.begin(), source_block_names.end());
    if (source_set.size() < 2) {
        res.error = "Join requires at least two distinct blocks.";
        res.diagnostics.push_back({"too_few_blocks", std::string(joined_name), "", res.error, true, false});
        return res;
    }

    std::vector<const FloorplanBlock*> sources;
    for (const std::string& name : source_set) {
        const FloorplanBlock* b = find_block_const(draft_floorplan_, name);
        if (b == nullptr) {
            res.error = "Source block '" + name + "' was not found.";
            res.diagnostics.push_back({"unknown_block", name, "", res.error, true, false});
            return res;
        }
        sources.push_back(b);
    }

    if (!source_set.contains(std::string(joined_name)) &&
        find_block_const(draft_floorplan_, joined_name) != nullptr) {
        res.error = "Block '" + std::string(joined_name) + "' already exists.";
        res.diagnostics.push_back({"duplicate_block_name", std::string(joined_name), "", res.error, true, false});
        return res;
    }

    for (const FloorplanBlock* b : sources) {
        if (b->from_rule_area && (b->hard_fence_um.has_value() || b->hard_fence_polygon_um.size() >= 3)) {
            res.error = "Cannot join block '" + b->name + "' because it has a hard placement rule area.";
            res.diagnostics.push_back({"rule_area_conflict", b->name, "", res.error, true, false});
            return res;
        }
    }

    std::set<std::string> all_refs;
    std::set<std::string> domains;
    double cohesion = 0.0;
    double region_w = 0.0;
    std::optional<FloorplanBox> union_target;
    for (const FloorplanBlock* b : sources) {
        for (const std::string& r : resolve_block_member_refs(base_board_, *b)) all_refs.insert(r);
        if (!b->domain.empty()) domains.insert(b->domain);
        cohesion = std::max(cohesion, b->cohesion_weight);
        region_w = std::max(region_w, b->region_weight);
        if (b->target_box_um.has_value() && is_valid_box(*b->target_box_um)) {
            if (!union_target.has_value()) {
                union_target = *b->target_box_um;
            } else {
                union_target->x0_um = std::min(union_target->x0_um, b->target_box_um->x0_um);
                union_target->y0_um = std::min(union_target->y0_um, b->target_box_um->y0_um);
                union_target->x1_um = std::max(union_target->x1_um, b->target_box_um->x1_um);
                union_target->y1_um = std::max(union_target->y1_um, b->target_box_um->y1_um);
            }
        }
    }

    FloorplanBlock joined;
    joined.name = std::string(joined_name);
    if (!joined_domain.empty()) {
        joined.domain = std::string(joined_domain);
    } else if (domains.size() == 1) {
        joined.domain = *domains.begin();
    } else {
        joined.domain = "mixed";
    }
    joined.refs.assign(all_refs.begin(), all_refs.end());
    joined.cohesion_weight = cohesion > 0.0 ? cohesion : 1.0;
    joined.region_weight = region_w > 0.0 ? region_w : 1.0;
    joined.source = "user";
    if (union_target.has_value()) {
        // Keep the union target box only if it passes board outline and keepout checks.
        BlockEditResult box_chk;
        if (check_box_legality(base_board_, draft_floorplan_, joined, *union_target, false, box_chk)) {
            joined.target_box_um = *union_target;
        }
    }

    // Replace source blocks with the joined block and rewrite pair rules cleanly.
    std::vector<FloorplanBlock> next_blocks;
    for (const FloorplanBlock& b : draft_floorplan_.blocks) {
        if (!source_set.contains(b.name)) next_blocks.push_back(b);
    }
    next_blocks.push_back(std::move(joined));
    draft_floorplan_.blocks = std::move(next_blocks);

    auto remap_name = [&](const std::string& name) -> std::string {
        return source_set.contains(name) ? std::string(joined_name) : name;
    };

    std::map<std::pair<std::string, std::string>, FloorplanKeepAway> merged_ka;
    for (FloorplanKeepAway ka : draft_floorplan_.keep_away) {
        std::string a = remap_name(ka.block_a);
        std::string b = remap_name(ka.block_b);
        if (a == b) continue;
        if (b < a) std::swap(a, b);
        ka.block_a = a;
        ka.block_b = b;
        auto [it, inserted] = merged_ka.emplace(std::make_pair(a, b), ka);
        if (!inserted) {
            it->second.min_distance_um = std::max(it->second.min_distance_um, ka.min_distance_um);
            it->second.weight = std::max(it->second.weight, ka.weight);
            it->second.hard = it->second.hard || ka.hard;
        }
    }
    draft_floorplan_.keep_away.clear();
    for (auto& [k, v] : merged_ka) {
        (void)k;
        draft_floorplan_.keep_away.push_back(std::move(v));
    }

    std::map<std::pair<std::string, std::string>, FloorplanAdjacency> merged_adj;
    for (FloorplanAdjacency adj : draft_floorplan_.adjacency) {
        std::string a = remap_name(adj.block_a);
        std::string b = remap_name(adj.block_b);
        if (a == b) continue;
        if (b < a) std::swap(a, b);
        adj.block_a = a;
        adj.block_b = b;
        auto [it, inserted] = merged_adj.emplace(std::make_pair(a, b), adj);
        if (!inserted) {
            it->second.weight = std::max(it->second.weight, adj.weight);
            if (adj.max_distance_um > 0.0 &&
                (it->second.max_distance_um <= 0.0 || adj.max_distance_um < it->second.max_distance_um)) {
                it->second.max_distance_um = adj.max_distance_um;
            }
        }
    }
    draft_floorplan_.adjacency.clear();
    for (auto& [k, v] : merged_adj) {
        (void)k;
        draft_floorplan_.adjacency.push_back(std::move(v));
    }

    canonicalize_floorplan(draft_floorplan_);
    pending_preview_.reset();

    const FloorplanBlock* saved = find_block_const(draft_floorplan_, joined_name);
    if (saved != nullptr) {
        res.applied_box_um = saved->target_box_um;
        res.estimate = estimate_block_area(base_board_, *saved);
        res.undersized = res.estimate->undersized;
        for (const std::size_t idx : resolve_block_member_indices(base_board_, *saved)) {
            if (base_board_.parts[idx].locked) res.locked_parts_preserved.push_back(base_board_.parts[idx].ref);
        }
    }
    std::sort(res.locked_parts_preserved.begin(), res.locked_parts_preserved.end());
    res.ok = true;
    return res;
}

BlockEditResult BlockFloorplanSession::set_block_box(std::string_view block_name,
                                                     const FloorplanBox& box_um,
                                                     bool as_hard_fence,
                                                     const BlockEstimateOptions& est_opt) {
    BlockEditResult res;
    FloorplanBlock* block = find_block_mut(draft_floorplan_, block_name);
    if (block == nullptr) {
        res.error = "Block '" + std::string(block_name) + "' was not found.";
        res.diagnostics.push_back({"unknown_block", std::string(block_name), "", res.error, true, false});
        return res;
    }

    if (!check_box_legality(base_board_, draft_floorplan_, *block, box_um, as_hard_fence, res)) {
        res.ok = false;
        return res;
    }

    if (as_hard_fence) {
        block->hard_fence_um = box_um;
    } else {
        block->target_box_um = box_um;
    }
    block->source = "user";
    pending_preview_.reset();

    const BlockAreaEstimate est = estimate_block_area(base_board_, *block, est_opt);
    res.applied_box_um = box_um;
    res.estimate = est;
    res.undersized = est.undersized;
    if (est.undersized) {
        // Advisory only: never reject a soft block edit because of an area estimate.
        res.diagnostics.push_back(
            {"undersized_block", block->name, "", est.undersized_reason, false, true});
    }
    res.ok = true;
    return res;
}

BlockEditResult BlockFloorplanSession::drag_block(std::string_view block_name,
                                                  double dx_um,
                                                  double dy_um,
                                                  const BlockEstimateOptions& est_opt) {
    BlockEditResult res;
    if (!std::isfinite(dx_um) || !std::isfinite(dy_um)) {
        res.error = "Drag offset must be finite.";
        res.diagnostics.push_back({"invalid_box", std::string(block_name), "", res.error, true, false});
        return res;
    }
    const FloorplanBlock* block = find_block_const(draft_floorplan_, block_name);
    if (block == nullptr) {
        res.error = "Block '" + std::string(block_name) + "' was not found.";
        res.diagnostics.push_back({"unknown_block", std::string(block_name), "", res.error, true, false});
        return res;
    }

    const bool edit_hard_fence = block->hard_fence_um.has_value() && !block->target_box_um.has_value();
    FloorplanBox current;
    if (block->target_box_um.has_value()) {
        current = *block->target_box_um;
    } else if (block->hard_fence_um.has_value()) {
        current = *block->hard_fence_um;
    } else {
        const BlockAreaEstimate est = estimate_block_area(base_board_, *block, est_opt);
        current = default_box_for_block(base_board_, *block, est);
    }
    const FloorplanBox moved{
        current.x0_um + dx_um,
        current.y0_um + dy_um,
        current.x1_um + dx_um,
        current.y1_um + dy_um,
    };
    return set_block_box(block_name, moved, edit_hard_fence, est_opt);
}

BlockEditResult BlockFloorplanSession::resize_block(std::string_view block_name,
                                                    double new_width_um,
                                                    double new_height_um,
                                                    BlockResizeAnchor anchor,
                                                    const BlockEstimateOptions& est_opt) {
    BlockEditResult res;
    if (!std::isfinite(new_width_um) || !std::isfinite(new_height_um) ||
        new_width_um <= 0.0 || new_height_um <= 0.0) {
        res.error = "New block width and height must be finite positive numbers.";
        res.diagnostics.push_back({"invalid_box", std::string(block_name), "", res.error, true, false});
        return res;
    }
    const FloorplanBlock* block = find_block_const(draft_floorplan_, block_name);
    if (block == nullptr) {
        res.error = "Block '" + std::string(block_name) + "' was not found.";
        res.diagnostics.push_back({"unknown_block", std::string(block_name), "", res.error, true, false});
        return res;
    }

    const bool edit_hard_fence = block->hard_fence_um.has_value() && !block->target_box_um.has_value();
    FloorplanBox current;
    if (block->target_box_um.has_value()) {
        current = *block->target_box_um;
    } else if (block->hard_fence_um.has_value()) {
        current = *block->hard_fence_um;
    } else {
        const BlockAreaEstimate est = estimate_block_area(base_board_, *block, est_opt);
        current = default_box_for_block(base_board_, *block, est);
    }

    FloorplanBox resized;
    if (anchor == BlockResizeAnchor::Center) {
        const double cx = 0.5 * (current.x0_um + current.x1_um);
        const double cy = 0.5 * (current.y0_um + current.y1_um);
        resized = {cx - 0.5 * new_width_um, cy - 0.5 * new_height_um,
                   cx + 0.5 * new_width_um, cy + 0.5 * new_height_um};
    } else {
        resized = {current.x0_um, current.y0_um,
                   current.x0_um + new_width_um, current.y0_um + new_height_um};
    }
    return set_block_box(block_name, resized, edit_hard_fence, est_opt);
}

std::vector<BlockAreaEstimate> BlockFloorplanSession::estimate_all_blocks(
    const BlockEstimateOptions& options) const {
    std::vector<BlockAreaEstimate> out;
    out.reserve(draft_floorplan_.blocks.size());
    for (const FloorplanBlock& b : draft_floorplan_.blocks) {
        out.push_back(estimate_block_area(base_board_, b, options));
    }
    return out;
}

ReferenceMatchReport BlockFloorplanSession::match_reference_circuits(
    const std::vector<LayoutTemplate>& templates) const {
    return kr::match_reference_circuits(base_board_, part_facts_, templates);
}

const BlockPreviewState& BlockFloorplanSession::preview_placement_and_route(
    const BlockPreviewOptions& options) {
    BlockPreviewState preview;
    preview.floorplan = draft_floorplan_;
    canonicalize_floorplan(preview.floorplan);

    // 1. Compute advisory estimates separately. Never write them into hard constraints.
    preview.estimates.reserve(preview.floorplan.blocks.size());
    for (const FloorplanBlock& b : preview.floorplan.blocks) {
        preview.estimates.push_back(estimate_block_area(base_board_, b, options.estimate_options));
    }

    // 2. Match Item 388 reference circuits. Attach only pin-clean matched templates.
    FloorplanSpec run_spec = preview.floorplan;
    if (!options.reference_templates.empty()) {
        ReferenceMatchReport ref_rep =
            kr::match_reference_circuits(base_board_, part_facts_, options.reference_templates);
        preview.reference_matches = std::move(ref_rep.matches);
        if (options.apply_matched_templates && !ref_rep.accepted_layout_plan.targets.empty()) {
            run_spec.layout = std::move(ref_rep.accepted_layout_plan);
        }
    }

    // 3. Snapshot all locked parts on the base board before running placement on a private copy.
    struct LockedPose {
        std::string ref;
        Vec2 pos_um;
        double angle_deg = 0.0;
        PlacerSide side = PlacerSide::Front;
    };
    std::vector<LockedPose> locked_before;
    for (const PlacerPart& p : base_board_.parts) {
        if (p.locked) locked_before.push_back({p.ref, p.pos_um, p.angle_deg, p.side});
    }

    // 4. Run placement strictly on a private copy of base_board_.
    const PlacerBoard private_input = base_board_;
    const PlacerResult placed = place_board(private_input, run_spec, options.placer_options);
    preview.placer_report = placed.report;
    preview.preview_board = placed.board;
    preview.placement_legality =
        verify_placement_legality(preview.preview_board, run_spec, options.placer_options, &base_board_);

    // 5. Kill criterion check: confirm that zero locked parts moved.
    std::map<std::string, const PlacerPart*> after_by_ref;
    for (const PlacerPart& p : preview.preview_board.parts) after_by_ref.emplace(p.ref, &p);
    for (const LockedPose& lp : locked_before) {
        const auto it = after_by_ref.find(lp.ref);
        if (it == after_by_ref.end()) {
            preview.locked_part_moved = true;
            preview.moved_locked_parts.push_back(lp.ref);
            continue;
        }
        const PlacerPart& after = *it->second;
        double da = std::fmod(std::abs(after.angle_deg - lp.angle_deg), 360.0);
        if (da > 180.0) da = 360.0 - da;
        const bool moved = std::abs(after.pos_um.x - lp.pos_um.x) > kPoseTolUm ||
                           std::abs(after.pos_um.y - lp.pos_um.y) > kPoseTolUm ||
                           da > kAngleTolDeg ||
                           after.side != lp.side;
        if (moved) {
            preview.locked_part_moved = true;
            preview.moved_locked_parts.push_back(lp.ref);
        } else {
            preview.locked_parts_verified.push_back(lp.ref);
        }
    }
    std::sort(preview.locked_parts_verified.begin(), preview.locked_parts_verified.end());
    std::sort(preview.moved_locked_parts.begin(), preview.moved_locked_parts.end());

    preview.placement_legal = placed.ok && preview.placement_legality.ok && !preview.locked_part_moved;
    if (preview.locked_part_moved) {
        preview.blocking_reasons.push_back("Preview moved one or more locked parts.");
    }
    if (!placed.ok || !preview.placement_legality.ok) {
        preview.blocking_reasons.push_back("Placement preview failed hard legality checks.");
    }

    // 6. Native KiCad board legality and optional routing preview on private copies.
    const KiCadDesignRules* rules_ptr = design_rules_ ? &(*design_rules_) : nullptr;
    if (base_pcb_.has_value() && base_placement_.has_value()) {
        const std::vector<PlacementMove> moves =
            extract_placement_moves(*base_placement_, preview.preview_board);
        const PlacementWriteResult write_res =
            apply_placement_moves_to_pcb_text(base_pcb_->raw_text, moves);
        if (!write_res.ok) {
            preview.placement_legal = false;
            preview.blocking_reasons.push_back("Failed to write preview placement into private KiCad copy.");
        } else {
            const KiCadPcb preview_pcb = read_kicad_pcb(write_res.pcb_text);
            const PlacementBoard preview_placement = extract_placement_board(preview_pcb);
            preview.kicad_placement_legality = check_placement_legality(preview_placement, rules_ptr);
            if (!preview.kicad_placement_legality->legal) {
                preview.placement_legal = false;
                preview.blocking_reasons.push_back("Native KiCad placement legality check failed.");
            }
            preview.preview_pcb_text = write_res.pcb_text;

            if (options.run_route && preview.placement_legal) {
                Board rboard = build_router_board_from_kicad_pcb(
                    preview_pcb, preview_placement, rules_ptr,
                    options.default_width_um, options.default_clearance_um,
                    options.default_via_diameter_um, options.default_via_drill_um);
                RouterOptions ropt = options.router_options;
                if (ropt.threads <= 0) ropt.threads = 1;
                RouteResult rres = route_board(rboard, ropt);
                BlockRoutePreviewSummary sum = summarize_route_result(rboard, rres, ropt);

                if (options.write_preview_pcb) {
                    std::vector<std::string> werrs;
                    std::string routed_pcb = write_placed_routed_kicad_pcb(
                        *base_pcb_, moves, rboard, rres, true, &werrs);
                    if (werrs.empty() && !routed_pcb.empty()) {
                        preview.preview_pcb_text = std::move(routed_pcb);
                    }
                }

                if (!sum.passed) {
                    preview.blocking_reasons.push_back("Route preview failed copper or clearance checks.");
                }
                preview.route_summary = std::move(sum);
                preview.preview_router_board = std::move(rboard);
                preview.preview_route_result = std::move(rres);
            }
        }
    } else if (options.run_route && preview.placement_legal) {
        Board rboard = build_router_board_from_placer_board(
            preview.preview_board, options.default_width_um, options.default_clearance_um,
            options.default_via_diameter_um, options.default_via_drill_um);
        RouterOptions ropt = options.router_options;
        if (ropt.threads <= 0) ropt.threads = 1;
        RouteResult rres = route_board(rboard, ropt);
        BlockRoutePreviewSummary sum = summarize_route_result(rboard, rres, ropt);
        if (!sum.passed) {
            preview.blocking_reasons.push_back("Route preview failed copper or clearance checks.");
        }
        preview.route_summary = std::move(sum);
        preview.preview_router_board = std::move(rboard);
        preview.preview_route_result = std::move(rres);
    }

    // Advisory undersized estimates never block acceptance of a legal placement and route.
    preview.acceptable = preview.placement_legal && !preview.locked_part_moved &&
                         (!options.run_route || preview.route_summary.passed);

    pending_preview_ = std::move(preview);
    return *pending_preview_;
}

bool BlockFloorplanSession::accept_preview(std::string* error) {
    if (!pending_preview_.has_value()) {
        if (error) *error = "No pending preview exists to accept.";
        return false;
    }
    if (pending_preview_->locked_part_moved) {
        if (error) *error = "Cannot accept preview: a locked part moved.";
        return false;
    }
    if (!pending_preview_->acceptable) {
        if (error) {
            *error = pending_preview_->blocking_reasons.empty()
                         ? "Cannot accept preview because checks failed."
                         : pending_preview_->blocking_reasons.front();
        }
        return false;
    }

    committed_floorplan_ = pending_preview_->floorplan;
    draft_floorplan_ = pending_preview_->floorplan;
    accepted_placed_board_ = pending_preview_->preview_board;
    accepted_router_board_ = pending_preview_->preview_router_board;
    accepted_route_result_ = pending_preview_->preview_route_result;
    accepted_pcb_text_ = pending_preview_->preview_pcb_text;
    pending_preview_.reset();
    return true;
}

void BlockFloorplanSession::cancel_preview(bool discard_draft_edits) {
    pending_preview_.reset();
    if (discard_draft_edits) {
        draft_floorplan_ = committed_floorplan_;
    }
}

// ---------------------------------------------------------------------------
// Deterministic, locale-independent JSON formatters
// ---------------------------------------------------------------------------

std::string format_block_area_estimate_json(const BlockAreaEstimate& est) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{"
       << "\"block_name\":" << json_escape(est.block_name)
       << ",\"estimate_only\":" << (est.estimate_only ? "true" : "false")
       << ",\"enforces_hard_constraint\":" << (est.enforces_hard_constraint ? "true" : "false")
       << ",\"member_count\":" << est.member_count
       << ",\"locked_member_count\":" << est.locked_member_count
       << ",\"connected_pad_count\":" << est.connected_pad_count
       << ",\"internal_net_count\":" << est.internal_net_count
       << ",\"boundary_net_count\":" << est.boundary_net_count
       << ",\"courtyard_area_mm2\":";
    write_num(os, est.courtyard_area_um2 / 1e6);
    os << ",\"gap_area_mm2\":";
    write_num(os, est.gap_area_um2 / 1e6);
    os << ",\"trace_allowance_mm2\":";
    write_num(os, est.trace_allowance_um2 / 1e6);
    os << ",\"total_estimated_area_mm2\":";
    write_num(os, est.total_estimated_area_um2 / 1e6);
    os << ",\"min_member_width_mm\":";
    write_num(os, est.min_member_width_um / 1000.0);
    os << ",\"min_member_height_mm\":";
    write_num(os, est.min_member_height_um / 1000.0);
    os << ",\"suggested_width_mm\":";
    write_num(os, est.suggested_width_um / 1000.0);
    os << ",\"suggested_height_mm\":";
    write_num(os, est.suggested_height_um / 1000.0);
    os << ",\"assigned_area_mm2\":";
    if (est.assigned_area_um2.has_value()) write_num(os, *est.assigned_area_um2 / 1e6);
    else os << "null";
    os << ",\"utilization_ratio\":";
    write_num(os, est.utilization_ratio);
    os << ",\"undersized\":" << (est.undersized ? "true" : "false")
       << ",\"undersized_reason\":" << json_escape(est.undersized_reason)
       << ",\"notes\":[";
    for (std::size_t i = 0; i < est.notes.size(); ++i) {
        if (i > 0) os << ",";
        os << json_escape(est.notes[i]);
    }
    os << "]}";
    return os.str();
}

std::string format_reference_matches_json(const std::vector<ReferenceCircuitMatch>& matches) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "[";
    for (std::size_t i = 0; i < matches.size(); ++i) {
        if (i > 0) os << ",";
        const ReferenceCircuitMatch& m = matches[i];
        os << "{"
           << "\"ic_ref\":" << json_escape(m.ic_ref)
           << ",\"status\":" << json_escape(reference_match_status_name(m.status))
           << ",\"accepted_for_placement\":" << (m.accepted_for_placement ? "true" : "false")
           << ",\"source\":{"
           << "\"mpn\":" << json_escape(m.source.mpn)
           << ",\"package\":" << json_escape(m.source.package)
           << ",\"device_kind\":" << json_escape(m.source.device_kind)
           << ",\"provider\":" << json_escape(m.source.provider)
           << ",\"reviewed\":" << (m.source.reviewed ? "true" : "false")
           << ",\"file\":" << json_escape(m.source.file)
           << ",\"title\":" << json_escape(m.source.title)
           << ",\"revision\":" << json_escape(m.source.revision)
           << ",\"sha256\":" << json_escape(m.source.sha256)
           << ",\"source_url\":" << json_escape(m.source.source_url)
           << "}"
           << ",\"matched_nets\":{";
        bool first_net = true;
        for (const auto& [k, v] : m.matched_nets) {
            if (!first_net) os << ",";
            first_net = false;
            os << json_escape(k) << ":" << json_escape(v);
        }
        os << "},\"pins\":[";
        for (std::size_t p = 0; p < m.pins.size(); ++p) {
            if (p > 0) os << ",";
            const auto& pin = m.pins[p];
            os << "{"
               << "\"pin_number\":" << json_escape(pin.pin_number)
               << ",\"template_pin_name\":" << json_escape(pin.template_pin_name)
               << ",\"template_function\":" << json_escape(pin.template_function)
               << ",\"board_pin_function\":" << json_escape(pin.board_pin_function)
               << ",\"board_net\":" << json_escape(pin.board_net)
               << ",\"matched\":" << (pin.matched ? "true" : "false")
               << "}";
        }
        os << "],\"parts\":[";
        for (std::size_t p = 0; p < m.parts.size(); ++p) {
            if (p > 0) os << ",";
            const auto& part = m.parts[p];
            os << "{"
               << "\"id\":" << json_escape(part.id)
               << ",\"role\":" << json_escape(part.role)
               << ",\"kind\":" << json_escape(part.kind)
               << ",\"board_ref\":" << json_escape(part.board_ref)
               << ",\"alternatives\":" << part.alternatives
               << ",\"matched\":" << (part.matched ? "true" : "false")
               << ",\"reason\":" << json_escape(part.reason)
               << "}";
        }
        os << "],\"deviations\":[";
        for (std::size_t d = 0; d < m.deviations.size(); ++d) {
            if (d > 0) os << ",";
            const auto& dev = m.deviations[d];
            os << "{"
               << "\"kind\":" << json_escape(dev.kind)
               << ",\"pin_number\":" << json_escape(dev.pin_number)
               << ",\"template_name\":" << json_escape(dev.template_name)
               << ",\"expected\":" << json_escape(dev.expected)
               << ",\"actual\":" << json_escape(dev.actual)
               << ",\"part_ref\":" << json_escape(dev.part_ref)
               << ",\"detail\":" << json_escape(dev.detail)
               << "}";
        }
        os << "],\"summary\":" << json_escape(m.summary) << "}";
    }
    os << "]";
    return os.str();
}

std::string format_block_preview_json(const BlockPreviewState& preview) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{"
       << "\"schema_version\":" << kBlockFloorplanSchemaVersion
       << ",\"acceptable\":" << (preview.acceptable ? "true" : "false")
       << ",\"placement_legal\":" << (preview.placement_legal ? "true" : "false")
       << ",\"locked_part_moved\":" << (preview.locked_part_moved ? "true" : "false")
       << ",\"locked_parts_verified\":[";
    for (std::size_t i = 0; i < preview.locked_parts_verified.size(); ++i) {
        if (i > 0) os << ",";
        os << json_escape(preview.locked_parts_verified[i]);
    }
    os << "],\"moved_locked_parts\":[";
    for (std::size_t i = 0; i < preview.moved_locked_parts.size(); ++i) {
        if (i > 0) os << ",";
        os << json_escape(preview.moved_locked_parts[i]);
    }
    os << "],\"advisory_estimates\":[";
    for (std::size_t i = 0; i < preview.estimates.size(); ++i) {
        if (i > 0) os << ",";
        os << format_block_area_estimate_json(preview.estimates[i]);
    }
    os << "],\"reference_matches\":" << format_reference_matches_json(preview.reference_matches)
       << ",\"route_summary\":{"
       << "\"ran\":" << (preview.route_summary.ran ? "true" : "false")
       << ",\"total_connections\":" << preview.route_summary.total_connections
       << ",\"routed_connections\":" << preview.route_summary.routed_connections
       << ",\"unrouted_connections\":" << preview.route_summary.unrouted_connections
       << ",\"vias\":" << preview.route_summary.vias
       << ",\"total_length_mm\":";
    write_num(os, preview.route_summary.total_length_mm);
    os << ",\"verifier_violations\":" << preview.route_summary.verifier_violations
       << ",\"all_nets_copper_connected\":" << (preview.route_summary.all_nets_copper_connected ? "true" : "false")
       << ",\"disconnected_nets\":[";
    for (std::size_t i = 0; i < preview.route_summary.disconnected_nets.size(); ++i) {
        if (i > 0) os << ",";
        os << json_escape(preview.route_summary.disconnected_nets[i]);
    }
    os << "],\"passed\":" << (preview.route_summary.passed ? "true" : "false")
       << "},\"blocking_reasons\":[";
    for (std::size_t i = 0; i < preview.blocking_reasons.size(); ++i) {
        if (i > 0) os << ",";
        os << json_escape(preview.blocking_reasons[i]);
    }
    os << "]}";
    return os.str();
}

}  // namespace kr
