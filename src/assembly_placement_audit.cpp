// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembly_placement_audit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>
#include <tuple>
#include <utility>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string to_lower_ascii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char ch : text) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string format_mm_fixed(double value_mm, int prec = 3) {
    if (!std::isfinite(value_mm)) return "0";
    if (std::abs(value_mm) < 1e-12) value_mm = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(prec) << value_mm;
    return os.str();
}

std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (unsigned char ch : text) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num(double value, int prec = 4) {
    if (!std::isfinite(value)) return "null";
    if (std::abs(value) < 1e-12) value = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(prec) << value;
    return os.str();
}

std::string json_opt_num(const std::optional<double>& value, int prec = 4) {
    if (!value.has_value()) return "null";
    return json_num(*value, prec);
}

std::string format_ref_pad(std::string_view ref, std::string_view pad) {
    if (pad.empty()) return std::string(ref);
    return std::string(ref) + "." + std::string(pad);
}

bool boxes_within(const Box& a, const Box& b, double margin_um) {
    if (a.empty() || b.empty()) return false;
    return !(a.x1 + margin_um < b.x0 || b.x1 + margin_um < a.x0 ||
             a.y1 + margin_um < b.y0 || b.y1 + margin_um < a.y0);
}

double shape_area_um2(const Shape& shape) {
    if (shape.kind == Shape::Kind::Circle) {
        return kPi * shape.r * shape.r;
    }
    if (shape.kind == Shape::Kind::Capsule) {
        return kPi * shape.r * shape.r + 2.0 * shape.r * norm(shape.b - shape.a);
    }
    if (shape.pts.size() < 3) return 0.0;
    double twice = 0.0;
    const std::size_t count = shape.pts.size();
    for (std::size_t idx = 0; idx < count; ++idx) {
        const Vec2 p0 = shape.pts[idx];
        const Vec2 p1 = shape.pts[(idx + 1) % count];
        twice += p0.x * p1.y - p1.x * p0.y;
    }
    return 0.5 * std::abs(twice);
}

double pad_copper_area_mm2(const PlacementPad& pad) {
    const double w_mm = std::max(0.0, pad.size_um.x) / 1000.0;
    const double h_mm = std::max(0.0, pad.size_um.y) / 1000.0;
    if (w_mm > 0.0 && h_mm > 0.0) {
        if (pad.pad_shape == "circle") {
            return 0.25 * kPi * w_mm * h_mm;
        }
        if (pad.pad_shape == "oval") {
            const double minor = std::min(w_mm, h_mm);
            const double major = std::max(w_mm, h_mm);
            return minor * (major - minor) + 0.25 * kPi * minor * minor;
        }
        return w_mm * h_mm;
    }
    double total_um2 = 0.0;
    for (const auto& shape : pad.copper_shapes_world) {
        total_um2 += shape_area_um2(shape);
    }
    return total_um2 / 1e6;
}

bool pad_has_layer(const PlacementPad& pad, std::string_view layer) {
    for (const auto& candidate : pad.copper_layers) {
        if (candidate == layer) return true;
    }
    return false;
}

bool pad_is_outer_layer(const PlacementPad& pad) {
    return pad_has_layer(pad, "F.Cu") || pad_has_layer(pad, "B.Cu");
}

bool via_touches_outer_layer(const KiCadVia& via) {
    if (!via.span_layers.empty()) {
        return via.spans_layer("F.Cu") || via.spans_layer("B.Cu");
    }
    if (!via.start_layer.empty() || !via.end_layer.empty()) {
        return via.start_layer == "F.Cu" || via.start_layer == "B.Cu" ||
               via.end_layer == "F.Cu" || via.end_layer == "B.Cu";
    }
    return via.via_type == "through";
}

Box union_pad_bbox(const PlacementPart& part) {
    Box bounds;
    for (const auto& pad : part.pads) {
        for (const auto& shape : pad.copper_shapes_world) {
            bounds.add(shape.bbox());
        }
    }
    return bounds;
}

double box_max_span_mm(const Box& bounds) {
    if (bounds.empty()) return 0.0;
    return std::max(bounds.x1 - bounds.x0, bounds.y1 - bounds.y0) / 1000.0;
}

bool part_is_non_component_marker(const PlacementPart& part) {
    const std::string ref_low = to_lower_ascii(part.reference);
    const std::string fp_low = to_lower_ascii(part.footprint);
    if (ref_low.rfind("tp", 0) == 0 || ref_low.rfind("fid", 0) == 0 ||
        ref_low.rfind("mh", 0) == 0 || ref_low.rfind("logo", 0) == 0) {
        return true;
    }
    if (fp_low.find("testpoint") != std::string::npos ||
        fp_low.find("fiducial") != std::string::npos ||
        fp_low.find("mountinghole") != std::string::npos ||
        fp_low.find("mounting_hole") != std::string::npos ||
        fp_low.find("symbol") != std::string::npos) {
        return true;
    }
    return false;
}

bool is_small_smt_part(const PlacementPart& part, double max_span_mm) {
    if (part.reference.empty() || part_is_non_component_marker(part)) return false;
    std::size_t smd_copper_pads = 0;
    for (const auto& pad : part.pads) {
        if (pad.pad_type == "thru_hole") return false;
        if (pad.pad_type == "smd" && pad.has_copper()) ++smd_copper_pads;
    }
    if (smd_copper_pads < 2 || smd_copper_pads > 6) return false;

    const auto& envelope = part.assembly_envelope();
    const Box bounds = !envelope.bbox_um.empty() ? envelope.bbox_um : union_pad_bbox(part);
    const double span_mm = box_max_span_mm(bounds);
    return span_mm > 0.0 && span_mm <= max_span_mm + 1e-6;
}

bool is_module_keyword(const PlacementPart& part) {
    const std::string combined =
        to_lower_ascii(part.footprint) + " " + to_lower_ascii(part.value) + " " +
        to_lower_ascii(part.reference);
    static constexpr std::string_view kKeywords[] = {
        "module", "daughter", "som", "esp32", "esp8266", "esp-12", "feather",
        "shield", "cm4", "cm5", "pico", "arduino", "teensy", "breakout",
        "display", "oled", "lcd", "rf_module", "modem", "carrier", "mezzanine",
        "compute",
    };
    for (std::string_view kw : kKeywords) {
        if (combined.find(kw) != std::string::npos) return true;
    }
    return false;
}

bool part_is_only_mounting_holes(const PlacementPart& part, double min_drill_um) {
    if (part.pads.empty()) return false;
    const std::string fp_low = to_lower_ascii(part.footprint);
    const std::string ref_low = to_lower_ascii(part.reference);
    if (fp_low.find("mountinghole") != std::string::npos ||
        fp_low.find("mounting_hole") != std::string::npos ||
        ref_low.rfind("mh", 0) == 0) {
        return true;
    }
    for (const auto& pad : part.pads) {
        if (!is_mounting_hole_placement_pad(part, pad, min_drill_um)) return false;
    }
    return true;
}

double dist_shapes_pair(const std::vector<Shape>& a_shapes, const std::vector<Shape>& b_shapes) {
    double best = 1e300;
    for (const auto& sa : a_shapes) {
        for (const auto& sb : b_shapes) {
            best = std::min(best, dist_shape_shape(sa, sb));
            if (best <= 0.0) return 0.0;
        }
    }
    return best;
}

double dist_point_shapes(Vec2 pt, const std::vector<Shape>& shapes) {
    double best = 1e300;
    for (const auto& sh : shapes) {
        best = std::min(best, dist_point_shape(pt, sh));
        if (best <= 0.0) return 0.0;
    }
    return best;
}

// Compute exact overhang depth (positive when the hole circle overlaps the shape)
// and center-to-envelope distance (0 when the hole center lies inside the shape).
std::pair<double, double> hole_envelope_overhang_um(Vec2 hole_center,
                                                    double hole_radius_um,
                                                    const std::vector<Shape>& shapes) {
    double max_overhang = -1e300;
    double min_center_dist = 1e300;
    for (const auto& sh : shapes) {
        if (point_in_shape(hole_center, sh)) {
            double depth_um = 0.0;
            if (sh.kind == Shape::Kind::Polygon && sh.pts.size() >= 3) {
                depth_um = dist_point_polyline_closed(hole_center, sh.pts);
            } else if (sh.kind == Shape::Kind::Circle) {
                depth_um = std::max(0.0, sh.r - norm(hole_center - sh.a));
            } else if (sh.kind == Shape::Kind::Capsule) {
                depth_um = std::max(0.0, sh.r - dist_point_segment(hole_center, sh.a, sh.b));
            }
            const double overhang = hole_radius_um + depth_um;
            if (overhang > max_overhang) max_overhang = overhang;
            min_center_dist = 0.0;
        } else {
            const double d_center = dist_point_shape(hole_center, sh);
            const double overhang = hole_radius_um - d_center;
            if (overhang > max_overhang) max_overhang = overhang;
            if (d_center < min_center_dist) min_center_dist = d_center;
        }
    }
    return {max_overhang, min_center_dist};
}

std::vector<std::string> expand_zone_layers_for_audit(const KiCadPcb& pcb,
                                                      const std::vector<std::string>& declared) {
    const auto board_cu = pcb.copper_layer_names();
    std::vector<std::string> out;
    auto push_unique = [&](const std::string& layer) {
        if (std::find(out.begin(), out.end(), layer) == out.end()) out.push_back(layer);
    };
    for (const auto& tok : declared) {
        if (tok == "*.Cu") {
            for (const auto& layer : board_cu) push_unique(layer);
        } else if (tok == "F&B.Cu") {
            push_unique("F.Cu");
            push_unique("B.Cu");
        } else if (tok == "*.Inner.Cu") {
            for (const auto& layer : board_cu) {
                if (pcb.is_inner_copper_layer(layer)) push_unique(layer);
            }
        } else {
            push_unique(tok);
        }
    }
    return out;
}

bool hint_contains_metric(std::string_view lower_text, std::string_view token) {
    std::size_t pos = lower_text.find(token);
    while (pos != std::string_view::npos) {
        const bool left_ok = (pos == 0) || !std::isalnum(static_cast<unsigned char>(lower_text[pos - 1]));
        const std::size_t end_pos = pos + token.size();
        const bool right_ok = (end_pos >= lower_text.size()) ||
                              (!std::isdigit(static_cast<unsigned char>(lower_text[end_pos])) &&
                               lower_text[end_pos] != '.');
        if (left_ok && right_ok) return true;
        pos = lower_text.find(token, pos + 1);
    }
    return false;
}

}  // namespace

const char* assembly_audit_class_name(AssemblyAuditClass cls) {
    switch (cls) {
        case AssemblyAuditClass::SolderHeatNear: return "solder-heat-near";
        case AssemblyAuditClass::HoleCovered: return "hole-covered";
        case AssemblyAuditClass::HoleHeadClear: return "hole-head-clear";
    }
    return "solder-heat-near";
}

const char* assembly_audit_severity_name(AssemblyAuditSeverity sev) {
    switch (sev) {
        case AssemblyAuditSeverity::Warning: return "warning";
        case AssemblyAuditSeverity::Note: return "note";
    }
    return "warning";
}

double resolve_hole_head_clearance_mm(double drill_mm,
                                      std::string_view library_id,
                                      std::string_view reference,
                                      const AssemblyPlacementAuditOptions& options,
                                      std::string* out_metric_size) {
    if (options.hole_head_clear_mm.has_value()) {
        if (out_metric_size) *out_metric_size = "custom";
        return *options.hole_head_clear_mm;
    }
    const double m3_default =
        (std::isfinite(options.default_m3_head_clear_mm) && options.default_m3_head_clear_mm > 0.0)
            ? options.default_m3_head_clear_mm
            : 3.3;

    if (std::isfinite(drill_mm) && drill_mm > 0.0) {
        if (drill_mm >= 1.9 && drill_mm < 2.45) {
            if (out_metric_size) *out_metric_size = "M2";
            return 2.4;
        }
        if (drill_mm >= 2.45 && drill_mm < 2.95) {
            if (out_metric_size) *out_metric_size = "M2.5";
            return 2.85;
        }
        if (drill_mm >= 2.95 && drill_mm < 3.85) {
            if (out_metric_size) *out_metric_size = "M3";
            return m3_default;
        }
        if (drill_mm >= 3.85 && drill_mm < 4.95) {
            if (out_metric_size) *out_metric_size = "M4";
            return 4.2;
        }
        if (drill_mm >= 4.95) {
            if (out_metric_size) *out_metric_size = "M5+";
            return std::max(m3_default, 0.85 * drill_mm + 0.5);
        }
    }

    const std::string hint = to_lower_ascii(library_id) + " " + to_lower_ascii(reference);
    if (hint_contains_metric(hint, "m2.5")) {
        if (out_metric_size) *out_metric_size = "M2.5";
        return 2.85;
    }
    if (hint_contains_metric(hint, "m2")) {
        if (out_metric_size) *out_metric_size = "M2";
        return 2.4;
    }
    if (hint_contains_metric(hint, "m3")) {
        if (out_metric_size) *out_metric_size = "M3";
        return m3_default;
    }
    if (hint_contains_metric(hint, "m4")) {
        if (out_metric_size) *out_metric_size = "M4";
        return 4.2;
    }

    if (out_metric_size) *out_metric_size = "default";
    return m3_default;
}

AssemblyPlacementAuditReport audit_assembly_placement(
    const KiCadPcb& pcb,
    const AssemblyPlacementAuditOptions& options) {
    if (!options.enabled) {
        AssemblyPlacementAuditReport disabled;
        disabled.enabled = false;
        disabled.read_only = true;
        disabled.options = options;
        return disabled;
    }
    const PlacementBoard placement = extract_placement_board(pcb);
    return audit_assembly_placement(pcb, placement, options);
}

AssemblyPlacementAuditReport audit_assembly_placement(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const AssemblyPlacementAuditOptions& options) {
    AssemblyPlacementAuditReport report;
    report.enabled = options.enabled;
    report.read_only = true;
    report.options = options;
    if (!options.enabled) return report;

    const double min_drill_um = std::max(0.0, options.mounting_hole_min_drill_mm) * 1000.0;

    // Pre-index non-keepout copper zones for solid-pour thermal-mass classification.
    struct CopperZoneRegion {
        std::string net_name;
        std::string connect_mode;
        std::string layer;
        Shape shape;
        Box bbox;
    };
    std::vector<CopperZoneRegion> copper_zones;
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || zone.net_name.empty()) continue;
        if (!zone.filled_polygons.empty()) {
            for (const auto& poly : zone.filled_polygons) {
                if (poly.pts_um.size() < 3) continue;
                Shape sh = Shape::polygon(poly.pts_um);
                Box bb = sh.bbox();
                copper_zones.push_back({zone.net_name, zone.connect_pads_mode, poly.layer, std::move(sh), bb});
            }
        } else if (zone.outline_um.size() >= 3) {
            Shape base_shape = Shape::polygon(zone.outline_um);
            Box bb = base_shape.bbox();
            for (const auto& layer : expand_zone_layers_for_audit(pcb, zone.layers)) {
                copper_zones.push_back({zone.net_name, zone.connect_pads_mode, layer, base_shape, bb});
            }
        }
    }

    // Collect mechanical mounting holes once for classes 2 and 3.
    struct MountingHoleInfo {
        const PlacementPart* part = nullptr;
        const PlacementPad* pad = nullptr;
        double radius_um = 0.0;
        double drill_mm = 0.0;
    };
    std::vector<MountingHoleInfo> mounting_holes;
    for (const auto& part : placement.parts) {
        for (const auto& pad : part.pads) {
            if (!is_mounting_hole_placement_pad(part, pad, min_drill_um)) continue;
            const double radius_um = 0.5 * std::max({pad.drill_um, pad.size_um.x, pad.size_um.y});
            if (radius_um <= kZeroGap) continue;
            mounting_holes.push_back({&part, &pad, radius_um, pad.drill_um / 1000.0});
        }
    }

    // -----------------------------------------------------------------------
    // 1. solder-heat-near
    // -----------------------------------------------------------------------
    if (std::isfinite(options.solder_heat_near_mm) && options.solder_heat_near_mm > 0.0) {
        const double threshold_um = options.solder_heat_near_mm * 1000.0;

        struct HeavyPadInfo {
            const PlacementPart* part = nullptr;
            const PlacementPad* pad = nullptr;
            Box bbox;
            bool affects_front = false;
            bool affects_back = false;
        };
        std::vector<HeavyPadInfo> heavy_pads;

        for (const auto& part : placement.parts) {
            if (part.reference.empty()) continue;
            for (const auto& pad : part.pads) {
                if (!pad.has_copper() || pad.copper_shapes_world.empty()) continue;
                if (is_mounting_hole_placement_pad(part, pad, min_drill_um)) continue;

                const double area_mm2 = pad_copper_area_mm2(pad);
                const bool explicit_solid =
                    pad.zone_connect.has_value() &&
                    (*pad.zone_connect == 2 || (*pad.zone_connect == 3 && pad.pad_type == "smd"));
                const bool explicit_no_solid =
                    pad.zone_connect.has_value() &&
                    (*pad.zone_connect == 0 || *pad.zone_connect == 1 ||
                     (*pad.zone_connect == 3 && pad.pad_type == "thru_hole"));

                bool overlaps_same_net_zone = false;
                bool in_solid_zone = false;
                if (!pad.net_name.empty()) {
                    for (const auto& cz : copper_zones) {
                        if (cz.net_name != pad.net_name) continue;
                        if (!pad_has_layer(pad, cz.layer)) continue;
                        if (!cz.bbox.inflated(kZeroGap).contains(pad.position_um)) continue;
                        if (dist_point_shape(pad.position_um, cz.shape) <= kZeroGap) {
                            overlaps_same_net_zone = true;
                            if (!explicit_no_solid &&
                                (cz.connect_mode == "yes" ||
                                 (cz.connect_mode == "thru_hole_only" && pad.pad_type == "thru_hole"))) {
                                in_solid_zone = true;
                                break;
                            }
                        }
                    }
                }

                const bool heavy_by_explicit_solid =
                    explicit_solid && (area_mm2 >= 1.0 || pad.pad_type == "thru_hole" || overlaps_same_net_zone);
                const bool heavy_by_solid_pour =
                    in_solid_zone &&
                    (area_mm2 >= options.heavy_pad_min_area_mm2 ||
                     (pad.pad_type == "thru_hole" && area_mm2 >= 2.0));
                const bool heavy_by_thermal_mass =
                    area_mm2 >= options.heavy_pad_min_area_mm2 &&
                    (overlaps_same_net_zone || area_mm2 >= std::max(options.heavy_pad_min_area_mm2, 6.0));

                if (!heavy_by_explicit_solid && !heavy_by_solid_pour && !heavy_by_thermal_mass) {
                    continue;
                }

                Box pbox;
                for (const auto& sh : pad.copper_shapes_world) pbox.add(sh.bbox());
                const bool affects_front = pad_has_layer(pad, "F.Cu") || pad.pad_type == "thru_hole";
                const bool affects_back = pad_has_layer(pad, "B.Cu") || pad.pad_type == "thru_hole";
                if (!affects_front && !affects_back) continue;
                heavy_pads.push_back({&part, &pad, pbox, affects_front, affects_back});
            }
        }

        for (const auto& small_part : placement.parts) {
            if (!is_small_smt_part(small_part, options.small_smt_max_span_mm)) continue;
            const Box small_bbox = union_pad_bbox(small_part);
            if (small_bbox.empty()) continue;

            for (const auto& heavy : heavy_pads) {
                if (small_part.reference == heavy.part->reference) continue;
                if (small_part.side == PlacementSide::Front && !heavy.affects_front) continue;
                if (small_part.side == PlacementSide::Back && !heavy.affects_back) continue;
                if (!boxes_within(small_bbox, heavy.bbox, threshold_um)) continue;

                double best_dist_um = 1e300;
                const PlacementPad* best_spad = nullptr;
                for (const auto& spad : small_part.pads) {
                    if (!spad.has_copper() || spad.copper_shapes_world.empty()) continue;
                    const double dist_um =
                        dist_shapes_pair(spad.copper_shapes_world, heavy.pad->copper_shapes_world);
                    if (dist_um < best_dist_um - kZeroGap ||
                        (std::abs(dist_um - best_dist_um) <= kZeroGap &&
                         (!best_spad || spad.pad_number < best_spad->pad_number))) {
                        best_dist_um = dist_um;
                        best_spad = &spad;
                    }
                }
                if (!best_spad || best_dist_um >= threshold_um - kZeroGap) continue;

                AssemblyPlacementFinding f;
                f.audit_class = AssemblyAuditClass::SolderHeatNear;
                f.severity = AssemblyAuditSeverity::Warning;
                f.refusal = false;
                f.feature_kind = "smt_part";
                f.primary_ref = small_part.reference;
                f.primary_pad = best_spad->pad_number;
                f.secondary_ref = heavy.part->reference;
                f.secondary_pad = heavy.pad->pad_number;
                f.layer = (small_part.side == PlacementSide::Front) ? "F.Cu" : "B.Cu";
                f.net_name = heavy.pad->net_name;
                f.primary_pos_um = best_spad->position_um;
                f.secondary_pos_um = heavy.pad->position_um;
                f.measured_mm = best_dist_um / 1000.0;
                f.threshold_mm = options.solder_heat_near_mm;
                f.reason = "Small SMT part " + format_ref_pad(f.primary_ref, f.primary_pad) +
                           " is " + format_mm_fixed(f.measured_mm) +
                           " mm edge-to-edge from heavy thermal-mass pad " +
                           format_ref_pad(f.secondary_ref, f.secondary_pad) +
                           " on " + f.layer + " (minimum " +
                           format_mm_fixed(f.threshold_mm) + " mm).";
                report.findings.push_back(std::move(f));
                ++report.counts.solder_heat_near;
            }
        }
    }

    // -----------------------------------------------------------------------
    // 2. hole-covered (strictly an assembly-sequence note, never a refusal)
    // -----------------------------------------------------------------------
    const double margin_um =
        std::isfinite(options.hole_covered_margin_mm) ? options.hole_covered_margin_mm * 1000.0 : 0.0;
    for (const auto& hole : mounting_holes) {
        const Box hole_box = Box{hole.pad->position_um.x - hole.radius_um,
                                 hole.pad->position_um.y - hole.radius_um,
                                 hole.pad->position_um.x + hole.radius_um,
                                 hole.pad->position_um.y + hole.radius_um};

        for (const auto& mod_part : placement.parts) {
            if (mod_part.reference.empty() || mod_part.reference == hole.part->reference) continue;
            if (part_is_only_mounting_holes(mod_part, min_drill_um)) continue;

            const auto& envelope = mod_part.assembly_envelope();
            if (envelope.empty()) continue;

            const double span_mm = box_max_span_mm(envelope.bbox_um);
            if (!is_module_keyword(mod_part) && span_mm < options.module_min_span_mm) continue;
            if (!boxes_within(envelope.bbox_um, hole_box, std::max(0.0, margin_um))) continue;

            const auto [overhang_um, center_dist_um] =
                hole_envelope_overhang_um(hole.pad->position_um, hole.radius_um, envelope.shapes_world);
            if (overhang_um <= -margin_um + kZeroGap) continue;

            AssemblyPlacementFinding f;
            f.audit_class = AssemblyAuditClass::HoleCovered;
            f.severity = AssemblyAuditSeverity::Note;
            f.refusal = false;
            f.feature_kind = "module_overhang";
            f.primary_ref = mod_part.reference;
            f.secondary_ref = hole.part->reference;
            f.secondary_pad = hole.pad->pad_number;
            f.layer = (mod_part.side == PlacementSide::Front) ? "F.Cu" : "B.Cu";
            f.primary_pos_um = {mod_part.x_um, mod_part.y_um};
            f.secondary_pos_um = hole.pad->position_um;
            f.measured_mm = overhang_um / 1000.0;
            f.center_distance_mm = center_dist_um / 1000.0;
            f.threshold_mm = options.hole_covered_margin_mm;
            f.reason = "Assembly-sequence note: " + f.primary_ref + " on " + f.layer +
                       " overhangs mounting hole " + format_ref_pad(f.secondary_ref, f.secondary_pad) +
                       " by " + format_mm_fixed(f.measured_mm) +
                       " mm; install the fastener before mounting " + f.primary_ref + ".";
            report.findings.push_back(std::move(f));
            ++report.counts.hole_covered;
        }
    }

    // -----------------------------------------------------------------------
    // 3. hole-head-clear
    // -----------------------------------------------------------------------
    const bool head_clear_enabled =
        !options.hole_head_clear_mm.has_value() ||
        (std::isfinite(*options.hole_head_clear_mm) && *options.hole_head_clear_mm > 0.0);
    if (head_clear_enabled) {
        for (const auto& hole : mounting_holes) {
            std::string metric_size;
            const double head_clear_mm = resolve_hole_head_clearance_mm(
                hole.drill_mm, hole.part->footprint, hole.part->reference, options, &metric_size);
            if (!std::isfinite(head_clear_mm) || head_clear_mm <= 0.0) continue;
            const double head_clear_um = head_clear_mm * 1000.0;

            // 3a. Stitching vias and non-hole-net outer-layer vias.
            for (const auto& via : pcb.vias) {
                if (!via_touches_outer_layer(via)) continue;
                const double center_dist_um = norm(via.position_um - hole.pad->position_um);
                const double edge_dist_um = std::max(0.0, center_dist_um - 0.5 * via.size_um);
                if (edge_dist_um >= head_clear_um - kZeroGap) continue;

                const bool is_stitch =
                    !hole.pad->net_name.empty() && via.net_name == hole.pad->net_name;
                AssemblyPlacementFinding f;
                f.audit_class = AssemblyAuditClass::HoleHeadClear;
                f.severity = AssemblyAuditSeverity::Warning;
                f.refusal = false;
                f.feature_kind = is_stitch ? "stitching_via" : "via";
                f.primary_ref = "via@" + format_mm_fixed(via.position_um.x / 1000.0, 3) + "," +
                                format_mm_fixed(via.position_um.y / 1000.0, 3);
                f.secondary_ref = hole.part->reference;
                f.secondary_pad = hole.pad->pad_number;
                f.layer = via.start_layer.empty() ? "F.Cu" : via.start_layer;
                f.net_name = via.net_name;
                f.metric_size = metric_size;
                f.primary_pos_um = via.position_um;
                f.secondary_pos_um = hole.pad->position_um;
                f.measured_mm = edge_dist_um / 1000.0;
                f.center_distance_mm = center_dist_um / 1000.0;
                f.threshold_mm = head_clear_mm;
                f.reason = std::string(is_stitch ? "Stitching via" : "Via") + " at (" +
                           format_mm_fixed(via.position_um.x / 1000.0) + ", " +
                           format_mm_fixed(via.position_um.y / 1000.0) + ") mm is " +
                           format_mm_fixed(f.measured_mm) + " mm edge (" +
                           format_mm_fixed(*f.center_distance_mm) +
                           " mm center) from mounting hole " +
                           format_ref_pad(f.secondary_ref, f.secondary_pad) + " at (" +
                           format_mm_fixed(hole.pad->position_um.x / 1000.0) + ", " +
                           format_mm_fixed(hole.pad->position_um.y / 1000.0) + ") mm (required >= " +
                           format_mm_fixed(head_clear_mm) + " mm for " + metric_size + ").";
                report.findings.push_back(std::move(f));
                ++report.counts.hole_head_clear;
            }

            // 3b. Non-hole-net outer-layer copper pads of other footprints.
            if (options.check_copper_features_in_head_clear) {
                const Box head_box = Box{hole.pad->position_um.x - head_clear_um,
                                         hole.pad->position_um.y - head_clear_um,
                                         hole.pad->position_um.x + head_clear_um,
                                         hole.pad->position_um.y + head_clear_um};
                for (const auto& other_part : placement.parts) {
                    if (other_part.reference.empty() ||
                        other_part.reference == hole.part->reference) {
                        continue;
                    }
                    if (part_is_only_mounting_holes(other_part, min_drill_um)) continue;

                    double best_edge_um = 1e300;
                    const PlacementPad* best_pad = nullptr;
                    for (const auto& opad : other_part.pads) {
                        if (!opad.has_copper() || !pad_is_outer_layer(opad)) continue;
                        if (!hole.pad->net_name.empty() && opad.net_name == hole.pad->net_name) continue;
                        Box op_box;
                        for (const auto& sh : opad.copper_shapes_world) op_box.add(sh.bbox());
                        if (!boxes_within(op_box, head_box, 0.0)) continue;
                        const double edge_um =
                            dist_point_shapes(hole.pad->position_um, opad.copper_shapes_world);
                        if (edge_um < best_edge_um - kZeroGap ||
                            (std::abs(edge_um - best_edge_um) <= kZeroGap &&
                             (!best_pad || opad.pad_number < best_pad->pad_number))) {
                            best_edge_um = edge_um;
                            best_pad = &opad;
                        }
                    }
                    if (!best_pad || best_edge_um >= head_clear_um - kZeroGap) continue;

                    const double center_dist_um = norm(best_pad->position_um - hole.pad->position_um);
                    AssemblyPlacementFinding f;
                    f.audit_class = AssemblyAuditClass::HoleHeadClear;
                    f.severity = AssemblyAuditSeverity::Warning;
                    f.refusal = false;
                    f.feature_kind = "copper_pad";
                    f.primary_ref = other_part.reference;
                    f.primary_pad = best_pad->pad_number;
                    f.secondary_ref = hole.part->reference;
                    f.secondary_pad = hole.pad->pad_number;
                    f.layer = pad_has_layer(*best_pad, "F.Cu") ? "F.Cu" : "B.Cu";
                    f.net_name = best_pad->net_name;
                    f.metric_size = metric_size;
                    f.primary_pos_um = best_pad->position_um;
                    f.secondary_pos_um = hole.pad->position_um;
                    f.measured_mm = best_edge_um / 1000.0;
                    f.center_distance_mm = center_dist_um / 1000.0;
                    f.threshold_mm = head_clear_mm;
                    f.reason = "Copper pad " + format_ref_pad(f.primary_ref, f.primary_pad) +
                               " on " + f.layer + " is " + format_mm_fixed(f.measured_mm) +
                               " mm edge (" + format_mm_fixed(*f.center_distance_mm) +
                               " mm center) from mounting hole " +
                               format_ref_pad(f.secondary_ref, f.secondary_pad) + " at (" +
                               format_mm_fixed(hole.pad->position_um.x / 1000.0) + ", " +
                               format_mm_fixed(hole.pad->position_um.y / 1000.0) +
                               ") mm (required >= " + format_mm_fixed(head_clear_mm) + " mm for " +
                               metric_size + ").";
                    report.findings.push_back(std::move(f));
                    ++report.counts.hole_head_clear;
                }
            }
        }
    }

    // Strict deterministic sort independent of input order or thread scheduling.
    std::sort(report.findings.begin(), report.findings.end(),
              [](const AssemblyPlacementFinding& a, const AssemblyPlacementFinding& b) {
                  return std::tie(a.audit_class, a.secondary_ref, a.secondary_pad, a.primary_ref,
                                  a.primary_pad, a.feature_kind, a.layer, a.primary_pos_um.x,
                                  a.primary_pos_um.y, a.measured_mm, a.reason) <
                         std::tie(b.audit_class, b.secondary_ref, b.secondary_pad, b.primary_ref,
                                  b.primary_pad, b.feature_kind, b.layer, b.primary_pos_um.x,
                                  b.primary_pos_um.y, b.measured_mm, b.reason);
              });

    return report;
}

std::string format_assembly_placement_audit_json(const AssemblyPlacementAuditReport& report) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "    \"counts\": {"
       << "\"hole_covered\":" << report.counts.hole_covered << ","
       << "\"hole_head_clear\":" << report.counts.hole_head_clear << ","
       << "\"solder_heat_near\":" << report.counts.solder_heat_near << ","
       << "\"total\":" << report.counts.total()
       << "},\n";
    os << "    \"enabled\": " << (report.enabled ? "true" : "false") << ",\n";
    os << "    \"findings\": [";
    for (std::size_t idx = 0; idx < report.findings.size(); ++idx) {
        const auto& f = report.findings[idx];
        if (idx > 0) os << ",";
        os << "\n      {"
           << "\"center_distance_mm\":" << json_opt_num(f.center_distance_mm, 4) << ","
           << "\"class\":" << json_escape(assembly_audit_class_name(f.audit_class)) << ","
           << "\"feature_kind\":" << json_escape(f.feature_kind) << ","
           << "\"layer\":" << json_escape(f.layer) << ","
           << "\"measured_mm\":" << json_num(f.measured_mm, 4) << ","
           << "\"metric_size\":" << (f.metric_size.empty() ? "null" : json_escape(f.metric_size)) << ","
           << "\"net\":" << (f.net_name.empty() ? "null" : json_escape(f.net_name)) << ","
           << "\"primary_pad\":" << (f.primary_pad.empty() ? "null" : json_escape(f.primary_pad)) << ","
           << "\"primary_pos_mm\":[" << json_num(f.primary_pos_um.x / 1000.0, 4) << ","
           << json_num(f.primary_pos_um.y / 1000.0, 4) << "],"
           << "\"primary_ref\":" << json_escape(f.primary_ref) << ","
           << "\"reason\":" << json_escape(f.reason) << ","
           << "\"refusal\":" << (f.refusal ? "true" : "false") << ","
           << "\"secondary_pad\":" << (f.secondary_pad.empty() ? "null" : json_escape(f.secondary_pad)) << ","
           << "\"secondary_pos_mm\":[" << json_num(f.secondary_pos_um.x / 1000.0, 4) << ","
           << json_num(f.secondary_pos_um.y / 1000.0, 4) << "],"
           << "\"secondary_ref\":" << json_escape(f.secondary_ref) << ","
           << "\"severity\":" << json_escape(assembly_audit_severity_name(f.severity)) << ","
           << "\"threshold_mm\":" << json_num(f.threshold_mm, 4)
           << "}";
    }
    if (!report.findings.empty()) os << "\n    ";
    os << "],\n";
    os << "    \"read_only\": " << (report.read_only ? "true" : "false") << ",\n";
    os << "    \"thresholds\": {"
       << "\"check_copper_features_in_head_clear\":"
       << (report.options.check_copper_features_in_head_clear ? "true" : "false") << ","
       << "\"default_m3_head_clear_mm\":" << json_num(report.options.default_m3_head_clear_mm, 4) << ","
       << "\"heavy_pad_min_area_mm2\":" << json_num(report.options.heavy_pad_min_area_mm2, 4) << ","
       << "\"hole_covered_margin_mm\":" << json_num(report.options.hole_covered_margin_mm, 4) << ","
       << "\"hole_head_clear_mm\":" << json_opt_num(report.options.hole_head_clear_mm, 4) << ","
       << "\"module_min_span_mm\":" << json_num(report.options.module_min_span_mm, 4) << ","
       << "\"mounting_hole_min_drill_mm\":" << json_num(report.options.mounting_hole_min_drill_mm, 4) << ","
       << "\"small_smt_max_span_mm\":" << json_num(report.options.small_smt_max_span_mm, 4) << ","
       << "\"solder_heat_near_mm\":" << json_num(report.options.solder_heat_near_mm, 4)
       << "}\n";
    os << "  }";
    return os.str();
}

}  // namespace kr
