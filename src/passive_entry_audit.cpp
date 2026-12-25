// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/passive_entry_audit.hpp"

#include "kr/placement_io.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

bool passive(const KiCadFootprint& fp) {
    if (fp.dnp || fp.pads.size() != 2 || fp.reference.size() < 2) return false;
    const auto& ref = fp.reference;
    if (ref[0] != 'R' && ref[0] != 'L' && ref[0] != 'C' && !ref.starts_with("FB")) return false;
    const std::size_t first = ref.starts_with("FB") ? 2 : 1;
    return first < ref.size() && ref.find_first_not_of("0123456789", first) == std::string::npos &&
           fp.pads[0].pad_type == "smd" && fp.pads[1].pad_type == "smd";
}

// The pad is the core plus a round margin. Keep the corner radius when we
// test both tracks and filled polygons. A bounding box can touch a false corner.
struct Contact {
    Shape core;
    double margin = 0;

    bool touches(Vec2 a, Vec2 b) const {
        return dist_segment_shape(a, b, core) <= margin + kZeroGap;
    }
};

Contact contact(const KiCadPad& pad, const KiCadSExpr& node) {
    if (pad.pad_shape != "roundrect") return {pad.copper_shape_world()};
    const auto* ratio = node.find("roundrect_rratio");
    const double r = std::min(pad.size_um.x, pad.size_um.y) *
                     std::clamp(ratio ? ratio->number_at(1) : 0.25, 0.0, 0.5);
    auto inner = pad;
    if (2 * r >= std::min(pad.size_um.x, pad.size_um.y)) {
        inner.pad_shape = "oval";
        return {inner.copper_shape_world()};
    }
    inner.size_um = inner.size_um - Vec2{2 * r, 2 * r};
    return {inner.copper_shape_world(), r};
}

void include_width(PassivePadEntry& out, double width) {
    if (out.min_width_um == 0 || width < out.min_width_um) out.min_width_um = width;
    out.max_width_um = std::max(out.max_width_um, width);
}

using Tracks = std::vector<KiCadSegment>;

// Follow an unbranched run. At a junction there is no unique continuation.
// A track through a pad has one entry for each end outside the pad.
void follow(PassivePadEntry& out, const Tracks& tracks, const KiCadSegment& track,
            const Contact& pad, Vec2 end, Vec2 other) {
    if (pad.touches(end, end)) return;
    out.widths_um.push_back(track.width_um);
    include_width(out, track.width_um);
    // Find the first boundary on the way in, also for a track through the pad.
    double lo = 0, hi = 1;
    for (int i = 0; i < 48; ++i) {
        const double t = (lo + hi) / 2;
        if (pad.touches(end, end + (other - end) * t)) hi = t;
        else lo = t;
    }
    double length = hi * track.length_um();
    Vec2 from = end + (other - end) * hi;
    const KiCadSegment* incoming = nullptr;
    const auto* current = &track;
    for (std::size_t n = 0; n < tracks.size() && length < 250 - 2 * kZeroGap; ++n) {
        const KiCadSegment* next = nullptr;
        Vec2 far;
        for (const auto& candidate : tracks) {
            if (&candidate == current || &candidate == incoming) continue;
            const bool start = norm(candidate.start_um - end) <= kZeroGap;
            if (!start && norm(candidate.end_um - end) > kZeroGap) {
                // A T or crossing can lie inside a single span. Check only the
                // part outside the pad, before following a change of width.
                if (segments_intersect(from, end, candidate.start_um, candidate.end_um)) return;
                continue;
            }
            if (next) return;
            next = &candidate;
            far = start ? candidate.end_um : candidate.start_um;
        }
        if (!next) break;
        include_width(out, next->width_um);
        length += next->length_um();
        from = end;
        end = far;
        incoming = current;
        current = next;
    }
}

void pours(PassivePadEntry& out, const KiCadPcb& pcb, const KiCadPad& pad,
           const Contact& shape, const KiCadSExpr& fp, const std::string& layer) {
    const auto* inherited = fp.find("zone_connect");
    int mode = pad.zone_connect.value_or(-1);
    if (mode < 0 && inherited) {
        const auto& value = inherited->atom_at(1);
        if (value.size() == 1 && value[0] >= '0' && value[0] <= '3') mode = value[0] - '0';
    }
    if (mode == 0) return;
    const auto box = shape.core.bbox().inflated(shape.margin + kZeroGap);
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || zone.net_name != pad.net_name) continue;
        if (mode < 0 && zone.connect_pads_mode == "no") continue;
        for (const auto& poly : zone.filled_polygons) {
            const auto& b = poly.bbox_um;
            if (poly.layer != layer || poly.pts_um.size() < 3 || b.x1 < box.x0 || b.x0 > box.x1 ||
                b.y1 < box.y0 || b.y0 > box.y1) continue;
            if (dist_shape_shape(shape.core, Shape::polygon(poly.pts_um)) > shape.margin + kZeroGap) continue;
            // "Thermal relief for PTH only" gives solid copper on an SMD pad.
            if (mode == 2 || mode == 3 || (mode < 0 && (zone.connect_pads_mode == "yes" ||
                                                      zone.connect_pads_mode == "thru_hole_only")))
                out.solid = true;
            else
                out.thermal = true;
            break;
        }
    }
}

}  // namespace

PassiveEntryReport audit_passive_entries(const KiCadPcb& pcb, PassiveEntryProfile profile) {
    if (!std::isfinite(profile.max_body_mm) || profile.max_body_mm <= 0 ||
        !std::isfinite(profile.max_ratio) || profile.max_ratio < 1)
        throw std::invalid_argument("Passive entry needs a positive body limit and a ratio of at least one");
    PassiveEntryReport report;
    report.profile = profile;
    if (std::none_of(pcb.footprints.begin(), pcb.footprints.end(), passive)) return report;
    const auto placement = extract_placement_board(pcb);
    std::map<std::size_t, const PlacementPart*> parts;
    for (const auto& part : placement.parts) parts.emplace(part.top_level_index, &part);
    std::map<std::pair<std::string, std::string>, Tracks> tracks;
    auto add = [&](const KiCadSegment& s) {
        if (s.width_um > 0 && s.length_um() > kZeroGap)
            tracks[{s.net_name, s.layer}].push_back(s);
    };
    for (const auto& s : pcb.segments) add(s);
    for (const auto& arc : pcb.arcs)
        for (const auto& s : arc.chords()) add(s);

    for (const auto& fp : pcb.footprints) {
        if (!passive(fp)) continue;
        const auto it = parts.find(fp.top_level_index);
        const auto body = it == parts.end() ? Box{} : it->second->local_body_um;
        if (body.empty() || body.x1 <= body.x0 || body.y1 <= body.y0) {
            ++report.missing_body;
            continue;
        }
        PassiveEntryFinding f;
        f.body_mm = std::max(body.x1 - body.x0, body.y1 - body.y0) / 1000;
        if (f.body_mm > profile.max_body_mm) continue;
        const auto& node = pcb.root.items[fp.top_level_index];
        const auto pads = node.find_all("pad");
        // Placement bounds can be complete even when the contact model
        // cannot represent a cut corner. Skip the pair for tracks and pours.
        if (pads.size() != 2 || it->second->pads.size() != 2 ||
            std::any_of(pads.begin(), pads.end(), [](const auto* pad) {
                return pad->find("chamfer") || pad->find("chamfer_ratio");
            }) ||
            std::any_of(it->second->pads.begin(), it->second->pads.end(), [](const auto& pad) {
                return !pad.copper_bounds_complete || pad.pad_shape == "custom";
            }) || std::any_of(fp.pads.begin(), fp.pads.end(), [&](const auto& pad) {
                return pad.net_name.empty() || !pad.on_layer(fp.layer);
            })) {
            ++report.unsupported_pads;
            continue;
        }
        ++report.checked;
        f.reference = fp.reference;
        for (std::size_t i = 0; i < 2; ++i) {
            auto& out = f.pads[i];
            const auto& pad = fp.pads[i];
            out.pad = pad.pad_number;
            const auto shape = contact(pad, *pads[i]);
            const auto& net = tracks[{pad.net_name, fp.layer}];
            const Box box = shape.core.bbox().inflated(shape.margin + kZeroGap);
            for (const auto& s : net) {
                const auto a = s.start_um, b = s.end_um;
                if (std::max(a.x, b.x) < box.x0 || std::min(a.x, b.x) > box.x1 ||
                    std::max(a.y, b.y) < box.y0 || std::min(a.y, b.y) > box.y1) continue;
                if (!shape.touches(a, b)) continue;
                follow(out, net, s, shape, s.start_um, s.end_um);
                follow(out, net, s, shape, s.end_um, s.start_um);
            }
            std::sort(out.widths_um.begin(), out.widths_um.end());
            pours(out, pcb, pad, shape, node, fp.layer);
        }
        if (f.pads[1].pad < f.pads[0].pad) std::swap(f.pads[0], f.pads[1]);
        const auto& [a, b] = f.pads;
        const auto na = a.widths_um.size(), nb = b.widths_um.size();
        f.count_mismatch = std::max(na, nb) > profile.max_ratio * std::min(na, nb);
        f.pour_mismatch = a.solid != b.solid || a.thermal != b.thermal;
        if (na && nb) {
            // Compare matching widths. Two identical sets of narrow and wide tracks are balanced.
            auto compare = [&](double x, double y) {
                f.width_ratio = std::max(f.width_ratio, std::max(x, y) / std::min(x, y));
            };
            compare(a.min_width_um, b.min_width_um);
            compare(a.max_width_um, b.max_width_um);
            if (na == nb)
                for (std::size_t i = 0; i < na; ++i) compare(a.widths_um[i], b.widths_um[i]);
        }
        if (f.count_mismatch || f.pour_mismatch || f.width_ratio > profile.max_ratio)
            report.findings.push_back(std::move(f));
    }
    std::sort(report.findings.begin(), report.findings.end(), [](const auto& a, const auto& b) {
        return a.reference < b.reference;
    });
    return report;
}
}  // namespace kr
