// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dual_limit_drc.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "aperture_check.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

std::int64_t nm(double um) {
    const double value = um * 1000.0;
    if (!std::isfinite(value) || std::abs(value) >= 0x1p63)
        throw std::invalid_argument("DRC dimension outside integer nanometres");
    return std::llround(value);
}

const detail::JsonValue* child(const detail::JsonValue* node, const char* key) {
    if (!node) return nullptr;
    if (node->kind != detail::JsonValue::Kind::Object)
        throw std::invalid_argument(std::string("Expected project object containing ") + key);
    const auto it = node->obj_val.find(key);
    return it == node->obj_val.end() ? nullptr : &it->second;
}

}  // namespace

DualLimitProject parse_dual_limit_project(std::string_view project_json) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(project_json).parse(root, error)) throw std::invalid_argument(error);
    DualLimitProject project;
    project.rules = parse_kicad_project_rules(project_json).board_rules;
    const auto* settings = child(child(&root, "board"), "design_settings");
    if (const auto* count = child(child(settings, "rules"), "min_resolved_spokes")) {
        if (!count->is_int || count->int_val < 0 || count->int_val > std::numeric_limits<int>::max())
            throw std::invalid_argument("Invalid min_resolved_spokes");
        project.min_resolved_spokes = static_cast<int>(count->int_val);
    }
    if (const auto* levels = child(settings, "rule_severities")) {
        if (levels->kind != detail::JsonValue::Kind::Object)
            throw std::invalid_argument("Expected rule_severities object");
        for (const auto& [rule, level] : levels->obj_val)
            project.rule_severities.emplace(rule, level.str_val);
    }
    return project;
}

DualLimitDrcReport reconcile_dual_limit_drc(const KiCadPcb& pcb, const DualLimitProject& project,
                                            const FabCapabilityProfile& fabrication, std::int64_t tolerance_nm) {
    if (tolerance_nm < 0) throw std::invalid_argument("Negative DRC tolerance");
    DualLimitDrcReport report;
    report.production = audit_board_fab_profile(pcb, fabrication);

    // The second pass only gathers evidence. Extend its strict '<' to include
    // the top of the rounding band, then compare the measured integer nm below.
    FabCapabilityProfile probe;
    std::map<std::string, std::size_t> rows;
    const auto add = [&](FabFindingCode code, const char* constraint, const char* scope, const char* severity,
                         std::optional<double> source, std::optional<double> fab) {
        DrcLimitComparison row;
        row.constraint = constraint;
        row.scope = scope;
        const auto it = project.rule_severities.find(severity);
        row.project_severity = it == project.rule_severities.end() ? "error" : it->second;
        if (row.project_severity != "error" && row.project_severity != "warning" && row.project_severity != "ignore")
            throw std::invalid_argument(std::string("Invalid project severity for ") + severity);
        if (fab && *fab > 0) row.fabrication_limit_nm = nm(*fab);
        double upper_um = 0;
        if (source && *source >= 0) {
            const auto limit = nm(*source);
            if (limit >= std::numeric_limits<std::int64_t>::max() - tolerance_nm)
                throw std::invalid_argument("DRC tolerance exceeds measurement range");
            row.project_limit_nm = limit;
            if (row.project_severity == "error") upper_um = static_cast<double>(limit + tolerance_nm + 1) / 1000;
        }
        rows.emplace(fab_finding_code_name(code), report.limit_comparison.size());
        report.limit_comparison.push_back(std::move(row));
        return upper_um;
    };
    const auto& r = project.rules;
    using Code = FabFindingCode;
    probe.min_track_width_um = add(Code::BelowMinTrackWidth, "track_width", "", "track_width",
                                   r.min_track_width_um, fabrication.min_track_width_um);
    probe.min_copper_spacing_um = add(Code::CopperSpacingViolation, "clearance", "", "clearance",
                                      r.min_clearance_um, fabrication.min_copper_spacing_um);
    rows.emplace(fab_finding_code_name(Code::CopperTouching), report.limit_comparison.size() - 1);
    probe.min_via_drill_um = add(Code::BelowMinViaDrill, "via_drill", "", "drill_out_of_range",
                                 r.min_via_drill_um, fabrication.min_via_drill_um);
    probe.min_via_annular_ring_um = add(Code::BelowMinViaAnnularRing, "annular_ring", "via", "annular_width",
                                        r.min_via_annular_width_um, fabrication.min_via_annular_ring_um);
    probe.min_pth_annular_ring_um = add(Code::BelowMinPthAnnularRing, "annular_ring", "pth", "annular_width",
                                        r.min_via_annular_width_um, fabrication.min_pth_annular_ring_um);
    const double edge = add(Code::CopperToBoardEdge, "edge_clearance", "", "copper_edge_clearance",
                            r.min_copper_edge_clearance_um, fabrication.min_copper_to_routed_edge_um);
    if (edge > 0) probe.min_copper_to_routed_edge_um = edge;
    probe.pth_to_hole_um = add(Code::PthToHole, "hole_to_hole", "pth", "hole_to_hole",
                               r.min_hole_to_hole_um, fabrication.pth_to_hole_um);
    probe.via_to_via_um = add(Code::ViaToVia, "hole_to_hole", "via", "hole_to_hole",
                              r.min_hole_to_hole_um, fabrication.via_to_via_um);
    probe.npth_to_copper_um = add(Code::NpthToCopper, "npth_clearance", "", "hole_clearance",
                                  r.min_hole_clearance_um, fabrication.npth_to_copper_um);

    // Preserve multiplicity even for identical objects. The production pass
    // owns all of its hits, including sub-nanometre failures rounded to a limit.
    const auto key = [](const FabLimitFinding& f) {
        return std::tie(f.code, f.layer, f.subject, f.other, f.x_um, f.y_um, f.measured_um);
    };
    std::multiset<decltype(key(FabLimitFinding{}))> seen;
    const auto record = [&](const FabLimitFinding& f, bool production) {
        const auto it = rows.find(f.code);
        if (it == rows.end()) return;
        if (production) seen.insert(key(f));
        else if (const auto existing = seen.find(key(f)); existing != seen.end()) {
            seen.erase(existing);
            return;
        }
        auto& row = report.limit_comparison[it->second];
        const auto measured = nm(f.measured_um);
        std::string attribution;
        if (production) ++row.at_fabrication_limit;
        if (row.project_limit_nm && row.project_severity == "error") {
            const auto limit = *row.project_limit_nm;
            if (measured < limit - tolerance_nm) {
                attribution = "project_violation";
                ++row.project_violation;
            } else if (measured <= limit + tolerance_nm) {
                attribution = "at_project_limit";
                ++row.at_project_limit;
            }
        }
        if (attribution.empty()) {
            if (!production) return;
            attribution = "fabrication_only";
            ++row.fabrication_only;
        }
        report.findings.push_back({row.constraint, row.scope, attribution, f.layer, f.subject, f.other,
                                   nm(f.x_um), nm(f.y_um), measured, production});
    };
    for (const auto& f : report.production.hard_limit_findings) record(f, true);
    for (const auto& f : audit_board_fab_profile(pcb, probe).hard_limit_findings) record(f, false);
    std::sort(report.findings.begin(), report.findings.end(), [](const auto& a, const auto& b) {
        const auto order = [](const auto& f) {
            return std::tie(f.constraint, f.scope, f.layer, f.x_nm, f.y_nm, f.subject, f.other, f.measured_nm,
                            f.attribution, f.fabrication_violation);
        };
        return order(a) < order(b);
    });
    if (project.si) report.si = screen_routed_si(pcb, *project.si);
    return report;
}

namespace {

// A rectangle, oval or circle is a rounded rectangle with a suitable radius.
// Walk its straight edges and true quarter circles in order, including the
// pad's copper offset. KiCad angles are counter-clockwise on a Y-down board.
struct Perimeter {
    Vec2 center, half;
    double radius = 0;
    double angle;
    std::vector<KiCadArc> edges;

    explicit Perimeter(const KiCadPad& pad)
        : center(pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg)),
          half(pad.size_um * 0.5), angle(pad.rotation_deg) {
        if (half.x <= 0 || half.y <= 0) return;
        if (pad.pad_shape == "oval" || pad.pad_shape == "circle") radius = std::min(half.x, half.y);
        else if (pad.pad_shape == "roundrect" && pad.roundrect_rratio &&
                 *pad.roundrect_rratio >= 0 && *pad.roundrect_rratio <= 0.5)
            radius = 2 * std::min(half.x, half.y) * *pad.roundrect_rratio;
        else if (pad.pad_shape != "rect") return;

        const auto world = [&](Vec2 p) { return center + rotate(p, -angle); };
        const Vec2 normals[] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        for (int i = 0; i < 4; ++i) {
            const Vec2 n = normals[i], next = normals[i + 1];
            const Vec2 corner{(n.x + next.x) * (half.x - radius), (n.y + next.y) * (half.y - radius)};
            const Vec2 end = corner + n * radius;
            KiCadArc line;
            line.start_um = world(end - next * (2 * dot(corner, next)));
            line.mid_um = line.start_um;  // Degenerate arc represents the straight chord.
            line.end_um = world(end);
            if (line.length_um() > kZeroGap) edges.push_back(line);
            if (radius > 0) {
                KiCadArc arc;
                arc.start_um = line.end_um;
                arc.mid_um = world(corner + (n + next) * (radius / std::sqrt(2.0)));
                arc.end_um = world(corner + next * radius);
                edges.push_back(arc);
            }
        }
    }

    bool inside(Vec2 point) const {
        const Vec2 p = rotate(point - center, angle);
        const Vec2 d{std::max(0.0, std::abs(p.x) - half.x + radius),
                     std::max(0.0, std::abs(p.y) - half.y + radius)};
        return norm(d) <= radius + kZeroGap;
    }
};

using Fills = std::vector<const KiCadFilledPolygon*>;

bool covered(const KiCadFilledPolygon& f, Vec2 point) {
    return (f.bbox_um.empty() || f.bbox_um.contains(point)) && point_in_polygon(point, f.pts_um);
}

// Split at every boundary event, then classify open intervals in the union.
// This cancels doubled hole slits, tangencies, shared vertices and overlaps.
// Each circular run has two transitions, even across the start of the walk.
Fills count_contacts(const Perimeter& pad, const Fills& fills, ThermalSpokeAudit& result) {
    std::vector<bool> contact;
    Fills connected;
    for (const auto& edge : pad.edges) {
        const auto a = edge.start_um, b = edge.end_um;
        Box box;
        box.add(a);
        box.add(b);
        const bool straight = norm(edge.mid_um - a) == 0;
        if (!straight) box = box.inflated(pad.radius);
        std::vector<double> cuts{0, 1};
        for (const auto* fill : fills) {
            Vec2 p = fill->pts_um.back();
            for (const Vec2 q : fill->pts_um) {
                if (std::max(p.x, q.x) >= box.x0 - kZeroGap && std::min(p.x, q.x) <= box.x1 + kZeroGap &&
                    std::max(p.y, q.y) >= box.y0 - kZeroGap && std::min(p.y, q.y) <= box.y1 + kZeroGap) {
                    edge.edge_intersections(p, q, cuts);
                    if (straight && dist_point_segment(p, a, b) <= kZeroGap)
                        cuts.push_back(std::clamp(dot(p - a, b - a) / dot(b - a, b - a), 0.0, 1.0));
                }
                p = q;
            }
        }
        std::sort(cuts.begin(), cuts.end());
        const double length = edge.length_um();
        for (std::size_t i = 1; i < cuts.size(); ++i) {
            if ((cuts[i] - cuts[i - 1]) * length <= kZeroGap) continue;
            const auto point = edge.point_at((cuts[i] + cuts[i - 1]) * 0.5);
            // Coincident edges alone have no copper entering the pad.
            const auto delta = (point - pad.center) * (kZeroGap / norm(point - pad.center));
            bool hit = false;
            for (const auto* f : fills) {
                if (!covered(*f, point - delta) || !covered(*f, point + delta)) continue;
                hit = true;
                if (std::find(connected.begin(), connected.end(), f) == connected.end()) connected.push_back(f);
            }
            contact.push_back(hit);
        }
    }
    if (contact.empty()) {
        result.status = "unsupported";
        return {};
    }
    bool last = contact.back();
    for (bool hit : contact) {
        if (hit && !last) ++result.fill_spokes;
        last = hit;
    }
    if (!result.fill_spokes && last) result.status = "solid";
    return connected;
}

int track_exits(const KiCadPcb& pcb, const Perimeter& pad, const Fills& fills, const ThermalSpokeAudit& result) {
    std::set<std::pair<std::int64_t, std::int64_t>> exits;
    const auto check = [&](const KiCadSegment& track, const auto& point_at) {
        if (track.layer != result.layer || track.net_name != result.net || track.width_um <= 0) return;
        const bool start_inside = pad.inside(track.start_um);
        if (start_inside == pad.inside(track.end_um)) return;
        // A dangling end or an isolated island cannot resolve another spoke.
        const auto end = start_inside ? track.end_um : track.start_um;
        if (std::none_of(fills.begin(), fills.end(), [&](const auto* f) { return covered(*f, end); })) return;
        // Locate the exit to sub-nm precision, also for routed circular arcs.
        double in = start_inside ? 0 : 1, out = 1 - in;
        for (int i = 0; i < 52; ++i) {
            const double mid = (in + out) * 0.5;
            if (pad.inside(point_at(mid))) in = mid;
            else out = mid;
        }
        const auto point = point_at(in);
        if (std::none_of(fills.begin(), fills.end(), [&](const auto* f) { return covered(*f, point); }))
            exits.emplace(nm(point.x), nm(point.y));
    };
    for (const auto& s : pcb.segments)
        check(s, [&](double t) { return s.start_um + (s.end_um - s.start_um) * t; });
    for (const auto& a : pcb.arcs) check(a, [&](double t) { return a.point_at(t); });
    return static_cast<int>(exits.size());
}

}  // namespace

std::vector<ThermalSpokeAudit> audit_thermal_spoke_starvation(const KiCadPcb& pcb, int min_resolved_spokes) {
    if (min_resolved_spokes < 0) throw std::invalid_argument("Negative minimum spoke count");
    std::vector<ThermalSpokeAudit> results;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || pad.pad_type == "np_thru_hole") continue;
            const Perimeter perimeter(pad);
            for (const auto& layer : pad.copper_layers) {
                Fills fills;
                bool thermal = false, solid = false, disconnected = false;
                for (const auto& zone : pcb.zones) {
                    if (zone.is_keepout || zone.net_name != pad.net_name || !zone.on_layer(layer)) continue;
                    if (!zone.outline_um.empty() && !zone.contains(perimeter.center)) continue;
                    const auto& mode = zone.connect_pads_mode;
                    int connect = pad.zone_connect.value_or(-1);
                    if (connect < 0)
                        connect = mode == "no" ? 0 : mode == "yes" ? 2 : mode == "thru_hole_only" ? 3 : 1;
                    if (connect == 0) {
                        disconnected = true;
                        continue;
                    }
                    if (connect == 2 || (connect == 3 && pad.pad_type != "thru_hole")) {
                        solid = true;
                        continue;
                    }
                    thermal = true;
                    for (const auto& f : zone.filled_polygons)
                        if (f.layer == layer && (f.net_name.empty() || f.net_name == pad.net_name) &&
                            f.pts_um.size() >= 3) fills.push_back(&f);
                }
                if (!thermal && !solid && !disconnected) continue;
                ThermalSpokeAudit row{};
                row.reference = pad.footprint_ref.empty() ? fp.reference : pad.footprint_ref;
                row.pad_number = pad.pad_number;
                row.pad_uuid = pad.uuid;
                row.layer = layer;
                row.net = pad.net_name;
                row.x_nm = nm(pad.position_um.x);
                row.y_nm = nm(pad.position_um.y);
                row.min_resolved_spokes = min_resolved_spokes;
                if (solid) row.status = "solid";
                else if (!thermal) row.status = "disconnected";
                else if (fills.empty()) row.status = "unfilled";
                else if (perimeter.edges.empty()) row.status = "unsupported";
                else {
                    const auto connected = count_contacts(perimeter, fills, row);
                    if (row.status.empty()) {
                        row.track_exits = track_exits(pcb, perimeter, connected, row);
                        row.resolved_spokes = row.fill_spokes + row.track_exits;
                        row.status = row.resolved_spokes < min_resolved_spokes ? "starved_thermal" : "thermal";
                    }
                }
                results.push_back(std::move(row));
            }
        }
    }
    std::sort(results.begin(), results.end(), [](const auto& a, const auto& b) {
        const auto key = [](const auto& p) {
            return std::tie(p.reference, p.pad_number, p.layer, p.net, p.x_nm, p.y_nm, p.pad_uuid, p.status,
                            p.fill_spokes, p.track_exits);
        };
        return key(a) < key(b);
    });
    return results;
}

std::string format_dual_limit_drc_json(const DualLimitDrcReport& report, const std::vector<ThermalSpokeAudit>& pads) {
    using detail::plot_json_string;
    const auto limit = [](std::optional<std::int64_t> value) { return value ? std::to_string(*value) : "null"; };
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << R"({"schema_version":1,"production":)" << format_fab_profile_audit_json(report.production)
        << R"(,"limit_comparison":[)";
    for (std::size_t i = 0; i < report.limit_comparison.size(); ++i) {
        const auto& row = report.limit_comparison[i];
        out << (i ? "," : "") << R"({"constraint":)" << plot_json_string(row.constraint)
            << R"(,"scope":)" << plot_json_string(row.scope)
            << R"(,"project_limit_nm":)" << limit(row.project_limit_nm)
            << R"(,"fabrication_limit_nm":)" << limit(row.fabrication_limit_nm)
            << R"(,"project_severity":)" << plot_json_string(row.project_severity)
            << R"(,"project_violation":)" << row.project_violation << R"(,"at_project_limit":)" << row.at_project_limit
            << R"(,"at_fabrication_limit":)" << row.at_fabrication_limit << R"(,"fabrication_only":)" << row.fabrication_only << '}';
    }
    out << R"(],"findings":[)";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        out << (i ? "," : "") << R"({"constraint":)" << plot_json_string(f.constraint)
            << R"(,"scope":)" << plot_json_string(f.scope) << R"(,"attribution":)" << plot_json_string(f.attribution)
            << R"(,"subject":)" << plot_json_string(f.subject) << R"(,"other":)" << plot_json_string(f.other)
            << R"(,"layer":)" << plot_json_string(f.layer) << R"(,"x_nm":)" << f.x_nm << R"(,"y_nm":)" << f.y_nm
            << R"(,"measured_nm":)" << f.measured_nm << R"(,"fabrication_violation":)" << f.fabrication_violation << '}';
    }
    out << R"(],"thermal_spokes":[)";
    for (std::size_t i = 0; i < pads.size(); ++i) {
        const auto& p = pads[i];
        out << (i ? "," : "") << R"({"reference":)" << plot_json_string(p.reference)
            << R"(,"pad_number":)" << plot_json_string(p.pad_number) << R"(,"pad_uuid":)" << plot_json_string(p.pad_uuid)
            << R"(,"layer":)" << plot_json_string(p.layer) << R"(,"net":)" << plot_json_string(p.net)
            << R"(,"x_nm":)" << p.x_nm << R"(,"y_nm":)" << p.y_nm << R"(,"fill_spokes":)" << p.fill_spokes
            << R"(,"track_exits":)" << p.track_exits << R"(,"resolved_spokes":)" << p.resolved_spokes
            << R"(,"min_resolved_spokes":)" << p.min_resolved_spokes << R"(,"status":)" << plot_json_string(p.status) << '}';
    }
    out << ']';
    if (report.si) out << R"(,"si":)" << format_si_json(*report.si);
    out << '}';
    return out.str();
}

}  // namespace kr
