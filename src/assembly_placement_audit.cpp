// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembly_placement_audit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/commutation_loop.hpp"
#include "kr/decoupling_names.hpp"
#include "kr/decoupling_placement.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/region_infer.hpp"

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

bool ref_has_prefix_digit(std::string_view ref_low, std::string_view prefix_low) {
    if (ref_low.size() <= prefix_low.size()) return false;
    if (ref_low.compare(0, prefix_low.size(), prefix_low) != 0) return false;
    return std::isdigit(static_cast<unsigned char>(ref_low[prefix_low.size()])) != 0;
}

bool contains_digit_token(std::string_view lower_text, std::string_view token) {
    std::size_t pos = lower_text.find(token);
    while (pos != std::string_view::npos) {
        const bool left_ok = (pos == 0) || !std::isdigit(static_cast<unsigned char>(lower_text[pos - 1]));
        const std::size_t end_pos = pos + token.size();
        const bool right_ok = (end_pos >= lower_text.size()) ||
                              !std::isdigit(static_cast<unsigned char>(lower_text[end_pos]));
        if (left_ok && right_ok) return true;
        pos = lower_text.find(token, pos + 1);
    }
    return false;
}

double infer_chip_package_length_mm(std::string_view footprint) {
    const std::string fp_low = to_lower_ascii(footprint);
    struct ChipCode {
        std::string_view code;
        double length_mm;
    };
    static constexpr ChipCode kCodes[] = {
        {"01005", 0.4}, {"0201", 0.6}, {"0402", 1.0}, {"0603", 1.6},
        {"0805", 2.0},  {"1206", 3.2}, {"1210", 3.2}, {"1808", 4.5},
        {"1812", 4.5},  {"2220", 5.7}, {"2225", 5.7},
    };
    for (const auto& entry : kCodes) {
        if (contains_digit_token(fp_low, entry.code)) return entry.length_mm;
    }
    return 0.0;
}

struct ChipCapacitorInfo {
    const PlacementPart* part = nullptr;
    const PlacementPad* pad0 = nullptr;
    const PlacementPad* pad1 = nullptr;
    Vec2 center_um{};
    Vec2 u_axis{};
    double body_length_mm = 0.0;
    std::vector<Shape> copper_shapes;
    Box bbox;
};

bool extract_two_pad_chip_capacitor(const PlacementPart& part,
                                    const KiCadFootprint* fp,
                                    ChipCapacitorInfo& out) {
    if (part.reference.empty() || part_is_non_component_marker(part)) return false;
    if (fp && fp->dnp) return false;
    const std::string ref_low = to_lower_ascii(part.reference);
    if (ref_low.rfind("cp", 0) == 0 || ref_low.rfind("ec", 0) == 0 || ref_low.rfind("tc", 0) == 0) {
        return false;
    }
    if (!is_capacitor_reference(part.reference) && !is_capacitor_part(part.reference, part.footprint)) {
        return false;
    }
    if (fp && classify_capacitor_kind(*fp) == CapacitorKind::Electrolytic) return false;

    const std::string fp_low = to_lower_ascii(part.footprint);
    const std::string val_low = to_lower_ascii(part.value);
    static constexpr std::string_view kExcludedTerms[] = {
        "tantal", "electrolytic", "c_elec", "cp_", "cpol", "capae", "capmp", "cappr",
        "film", "radial", "axial", "trimmer", "supercap",
    };
    for (std::string_view term : kExcludedTerms) {
        if (fp_low.find(term) != std::string::npos || val_low.find(term) != std::string::npos) {
            return false;
        }
    }

    const PlacementPad* smd_pads[2] = {nullptr, nullptr};
    int smd_count = 0;
    for (const auto& pad : part.pads) {
        if (pad.pad_type == "thru_hole") return false;
        if (pad.pad_type == "smd" && pad.has_copper()) {
            if (smd_count >= 2) return false;
            smd_pads[smd_count++] = &pad;
        }
    }
    if (smd_count != 2) return false;

    const Vec2 axis_vec = smd_pads[1]->position_um - smd_pads[0]->position_um;
    const double axis_len = norm(axis_vec);
    if (axis_len <= kZeroGap) return false;

    out.part = &part;
    out.pad0 = smd_pads[0];
    out.pad1 = smd_pads[1];
    out.center_um = (smd_pads[0]->position_um + smd_pads[1]->position_um) * 0.5;
    out.u_axis = axis_vec * (1.0 / axis_len);

    if (!part.local_body_um.empty() && part.local_body_um.x1 > part.local_body_um.x0 &&
        part.local_body_um.y1 > part.local_body_um.y0) {
        out.body_length_mm = std::max(part.local_body_um.x1 - part.local_body_um.x0,
                                      part.local_body_um.y1 - part.local_body_um.y0) / 1000.0;
    } else {
        const double inferred = infer_chip_package_length_mm(part.footprint);
        out.body_length_mm = (inferred > 0.0) ? inferred : (axis_len / 1000.0);
    }

    out.copper_shapes.clear();
    out.bbox = Box{};
    for (const PlacementPad* pad : smd_pads) {
        for (const auto& sh : pad->copper_shapes_world) {
            out.copper_shapes.push_back(sh);
            out.bbox.add(sh.bbox());
        }
    }
    if (out.copper_shapes.empty()) {
        const Shape fallback = Shape::circle(out.center_um, 1.0);
        out.copper_shapes.push_back(fallback);
        out.bbox.add(fallback.bbox());
    }
    return true;
}

struct StressConnectorInfo {
    const PlacementPart* part = nullptr;
    std::vector<Shape> shapes;
    Box bbox;
};

bool is_stress_connector_part(const PlacementPart& part, const KiCadFootprint* fp, double min_drill_um) {
    if (part.reference.empty() || part_is_non_component_marker(part)) return false;
    if (fp && fp->dnp) return false;
    if (part_is_only_mounting_holes(part, min_drill_um)) return false;

    const std::string fp_low = to_lower_ascii(part.footprint);
    if (fp_low.find("solderjumper") != std::string::npos ||
        fp_low.find("solder_jumper") != std::string::npos ||
        fp_low.find("testpoint") != std::string::npos ||
        fp_low.find("fiducial") != std::string::npos) {
        return false;
    }

    const std::string ref_low = to_lower_ascii(part.reference);
    bool by_ref = ref_has_prefix_digit(ref_low, "j") || ref_has_prefix_digit(ref_low, "p") ||
                  ref_has_prefix_digit(ref_low, "con") || ref_has_prefix_digit(ref_low, "cn") ||
                  ref_has_prefix_digit(ref_low, "usb") || ref_has_prefix_digit(ref_low, "hdr") ||
                  ref_has_prefix_digit(ref_low, "tb");

    static constexpr std::string_view kConnTerms[] = {
        "connector", "pinheader", "pinsocket", "terminalblock", "terminal_block",
        "barreljack", "barrel_jack", "usb", "rj45", "hdmi", "dsub", "jst",
        "molex", "coaxial", "audiojack", "card_socket", "sd_card", "fpc", "ffc",
        "idc", "pcie", "sata",
    };
    bool by_lib = false;
    for (std::string_view term : kConnTerms) {
        if (fp_low.find(term) != std::string::npos) {
            by_lib = true;
            break;
        }
    }
    if (!by_ref && !by_lib) return false;

    // Exclude single-pad SMD test pads named P1/J1 unless they have a through-hole or connector library.
    bool has_tht = false;
    for (const auto& pad : part.pads) {
        if (pad.pad_type == "thru_hole" || pad.pad_type == "np_thru_hole") {
            has_tht = true;
            break;
        }
    }
    if (!by_lib && !has_tht && part.pads.size() < 2) return false;
    return true;
}

struct CutoutObstacle {
    const Shape* shape = nullptr;
    Box bbox;
};

bool segment_blocked_by_cutouts(Vec2 p, Vec2 q, const std::vector<CutoutObstacle>& cutouts) {
    if (cutouts.empty()) return false;
    const Vec2 v = q - p;
    const double seg_len = norm(v);
    if (seg_len <= 2.0) return false;
    const double eps = std::min(0.01, 1.0 / seg_len);
    const Vec2 p_in = p + v * eps;
    const Vec2 q_in = q - v * eps;
    const double sx0 = std::min(p_in.x, q_in.x);
    const double sx1 = std::max(p_in.x, q_in.x);
    const double sy0 = std::min(p_in.y, q_in.y);
    const double sy1 = std::max(p_in.y, q_in.y);
    for (const auto& obs : cutouts) {
        if (sx1 < obs.bbox.x0 - kZeroGap || sx0 > obs.bbox.x1 + kZeroGap ||
            sy1 < obs.bbox.y0 - kZeroGap || sy0 > obs.bbox.y1 + kZeroGap) {
            continue;
        }
        if (dist_segment_shape(p_in, q_in, *obs.shape) <= kZeroGap) return true;
    }
    return false;
}

bool ray_hit_segment_t(Vec2 p, Vec2 target, Vec2 a, Vec2 d, double& out_t) {
    const Vec2 r = target - p;
    const double denom = cross(r, d);
    if (std::abs(denom) <= 1e-12) return false;
    const Vec2 w = a - p;
    const double s = cross(w, d) / denom;
    if (s <= 1.0 - 1e-9) return false;
    const double t = cross(w, r) / denom;
    if (t < 0.0 || t > 1.0) return false;
    out_t = t;
    return true;
}

bool segment_segment_hit_t(Vec2 u, Vec2 v, Vec2 a, Vec2 d, double& out_t) {
    const Vec2 e = v - u;
    const double denom = cross(e, d);
    if (std::abs(denom) <= 1e-12) return false;
    const Vec2 w = a - u;
    const double s = cross(w, d) / denom;
    const double t = cross(w, e) / denom;
    if (s < -1e-9 || s > 1.0 + 1e-9 || t < 0.0 || t > 1.0) return false;
    out_t = t;
    return true;
}

struct SegmentStressHit {
    bool valid = false;
    double edge_dist_um = 1e300;
    double center_dist_um = 1e300;
    Vec2 closest_pt_um{};
    double angle_deg = 0.0;
};

SegmentStressHit measure_unblocked_segment_stress(
    const ChipCapacitorInfo& cap,
    Vec2 seg_a,
    Vec2 seg_b,
    double threshold_um,
    bool use_segment_tangent_only,
    const std::vector<CutoutObstacle>& cutouts) {
    SegmentStressHit best;
    const Vec2 d = seg_b - seg_a;
    const double seg_len = norm(d);
    if (seg_len <= kZeroGap) return best;

    Box seg_box;
    seg_box.add(seg_a);
    seg_box.add(seg_b);
    if (!boxes_within(cap.bbox, seg_box, threshold_um + kZeroGap)) return best;

    const Vec2 u_seg = d * (1.0 / seg_len);
    const double t_proj = std::clamp(dot(cap.center_um - seg_a, d) / (seg_len * seg_len), 0.0, 1.0);
    const Vec2 q0 = seg_a + d * t_proj;

    auto eval_sub = [&](double t0, double t1) {
        const Vec2 sub_a = seg_a + d * t0;
        const Vec2 sub_b = seg_a + d * t1;
        double edge_d = 1e300;
        for (const auto& sh : cap.copper_shapes) {
            edge_d = std::min(edge_d, dist_segment_shape(sub_a, sub_b, sh));
            if (edge_d <= 0.0) {
                edge_d = 0.0;
                break;
            }
        }
        if (edge_d >= threshold_um - kZeroGap) return;

        const double t_cl = std::clamp(t_proj, t0, t1);
        const Vec2 q_cl = seg_a + d * t_cl;
        const double c_dist = norm(cap.center_um - q_cl);

        double ang = 0.0;
        if (use_segment_tangent_only || (t_cl > 1e-9 && t_cl < 1.0 - 1e-9)) {
            const double cos_a = std::clamp(std::abs(dot(cap.u_axis, u_seg)), 0.0, 1.0);
            ang = std::acos(cos_a) * (180.0 / kPi);
        } else {
            const Vec2 radial = cap.center_um - q_cl;
            const double rad_len = norm(radial);
            if (rad_len > kZeroGap) {
                const double sin_a = std::clamp(std::abs(dot(cap.u_axis, radial * (1.0 / rad_len))), 0.0, 1.0);
                ang = std::asin(sin_a) * (180.0 / kPi);
            } else {
                const double cos_a = std::clamp(std::abs(dot(cap.u_axis, u_seg)), 0.0, 1.0);
                ang = std::acos(cos_a) * (180.0 / kPi);
            }
        }

        if (!best.valid || edge_d < best.edge_dist_um - kZeroGap ||
            (std::abs(edge_d - best.edge_dist_um) <= kZeroGap && ang > best.angle_deg + 1e-6)) {
            best.valid = true;
            best.edge_dist_um = edge_d;
            best.center_dist_um = c_dist;
            best.closest_pt_um = q_cl;
            best.angle_deg = ang;
        }
    };

    if (!segment_blocked_by_cutouts(cap.center_um, q0, cutouts)) {
        eval_sub(0.0, 1.0);
        return best;
    }

    // Direct path to closest point crosses a cutout (stress-relief slot). Partition
    // the segment into visible sub-segments using exact cutout shadow rays.
    Box tri_box = seg_box;
    tri_box.add(cap.center_um);
    std::vector<double> ts = {0.0, 1.0, t_proj};
    for (const auto& obs : cutouts) {
        if (!boxes_within(tri_box, obs.bbox, kZeroGap)) continue;
        const Shape& cut = *obs.shape;
        if (cut.kind == Shape::Kind::Polygon && cut.pts.size() >= 2) {
            const std::size_t n = cut.pts.size();
            for (std::size_t idx = 0; idx < n; ++idx) {
                double hit_t = 0.0;
                if (ray_hit_segment_t(cap.center_um, cut.pts[idx], seg_a, d, hit_t)) {
                    ts.push_back(hit_t);
                }
                if (segment_segment_hit_t(cut.pts[idx], cut.pts[(idx + 1) % n], seg_a, d, hit_t)) {
                    ts.push_back(hit_t);
                }
            }
        } else if (cut.kind == Shape::Kind::Circle && cut.r > 0.0) {
            const Vec2 to_c = cut.a - cap.center_um;
            const double dc = norm(to_c);
            if (dc > cut.r + kZeroGap) {
                const double sin_a = cut.r / dc;
                const double cos_a = std::sqrt(std::max(0.0, 1.0 - sin_a * sin_a));
                const Vec2 u_c = to_c * (1.0 / dc);
                const Vec2 perp_c{-u_c.y, u_c.x};
                const double len_t = dc * cos_a;
                const Vec2 t_pos = cap.center_um + (u_c * cos_a + perp_c * sin_a) * len_t;
                const Vec2 t_neg = cap.center_um + (u_c * cos_a - perp_c * sin_a) * len_t;
                double hit_t = 0.0;
                if (ray_hit_segment_t(cap.center_um, t_pos, seg_a, d, hit_t)) ts.push_back(hit_t);
                if (ray_hit_segment_t(cap.center_um, t_neg, seg_a, d, hit_t)) ts.push_back(hit_t);
            }
        }
    }

    std::sort(ts.begin(), ts.end());
    std::vector<double> uniq;
    uniq.reserve(ts.size());
    for (double val : ts) {
        if (uniq.empty() || val - uniq.back() > 1e-9) uniq.push_back(val);
    }
    for (std::size_t idx = 0; idx + 1 < uniq.size(); ++idx) {
        const double t_mid = 0.5 * (uniq[idx] + uniq[idx + 1]);
        const Vec2 q_mid = seg_a + d * t_mid;
        if (segment_blocked_by_cutouts(cap.center_um, q_mid, cutouts)) continue;
        eval_sub(uniq[idx], uniq[idx + 1]);
    }
    return best;
}

std::pair<Vec2, Vec2> closest_point_and_normal_on_shape(Vec2 p, const Shape& sh) {
    if (sh.kind == Shape::Kind::Circle) {
        const Vec2 v = p - sh.a;
        const double dist_v = norm(v);
        if (dist_v > kZeroGap) {
            const Vec2 u = v * (1.0 / dist_v);
            const Vec2 q = (dist_v > sh.r) ? (sh.a + u * sh.r) : p;
            return {q, u};
        }
        return {sh.a, Vec2{1.0, 0.0}};
    }
    if (sh.kind == Shape::Kind::Capsule) {
        const Vec2 d = sh.b - sh.a;
        const double len2 = dot(d, d);
        const double t = (len2 > 1e-18) ? std::clamp(dot(p - sh.a, d) / len2, 0.0, 1.0) : 0.0;
        const Vec2 core = sh.a + d * t;
        const Vec2 v = p - core;
        const double dist_v = norm(v);
        if (dist_v > kZeroGap) {
            const Vec2 u = v * (1.0 / dist_v);
            const Vec2 q = (dist_v > sh.r) ? (core + u * sh.r) : p;
            return {q, u};
        }
        return {core, Vec2{1.0, 0.0}};
    }
    if (sh.pts.size() >= 2) {
        double best_d2 = 1e300;
        Vec2 best_q = sh.pts[0];
        Vec2 best_n{1.0, 0.0};
        const std::size_t n = sh.pts.size();
        for (std::size_t idx = 0; idx < n; ++idx) {
            const Vec2 a = sh.pts[idx];
            const Vec2 b = sh.pts[(idx + 1) % n];
            const Vec2 e = b - a;
            const double len2 = dot(e, e);
            const double t = (len2 > 1e-18) ? std::clamp(dot(p - a, e) / len2, 0.0, 1.0) : 0.0;
            const Vec2 q = a + e * t;
            const Vec2 diff = p - q;
            const double d2 = dot(diff, diff);
            if (d2 < best_d2) {
                best_d2 = d2;
                best_q = q;
                const double dl = std::sqrt(d2);
                if (dl > kZeroGap) {
                    best_n = diff * (1.0 / dl);
                } else if (len2 > 1e-18) {
                    const double el = std::sqrt(len2);
                    best_n = Vec2{-e.y / el, e.x / el};
                }
            }
        }
        return {best_q, best_n};
    }
    return {p, Vec2{1.0, 0.0}};
}

std::string cap_stress_limit_source(double cap_stress_mm, bool direction_rule_applied) {
    const bool is_default_dist = std::abs(cap_stress_mm - 5.0) <= 1e-9;
    std::string src = is_default_dist ? "Knowles (5 mm stress zone)" : "User distance limit";
    if (direction_rule_applied) {
        src += "; Murata/KEMET/TDK (orientation rule)";
    } else {
        src += "; Murata (direction rule not valid for a cutting disc)";
    }
    return src;
}

void write_assembler_gaps(std::ostream& os, const AssemblerProfile& profile, const AssemblerGapReport& gaps) {
    const auto& source = profile.source;
    os << "    \"assembler_gaps\": {\"assembler\":" << json_escape(profile.assembler)
       << ",\"version\":" << json_escape(profile.version)
       << ",\"effective_date\":" << json_escape(profile.effective_date)
       << ",\"measurement_basis\":" << json_escape(profile.measurement_basis)
       << ",\"source\":{\"limit\":" << json_escape(source.limit)
       << ",\"page\":" << json_escape(source.page) << ",\"read_on\":" << json_escape(source.read_on)
       << ",\"conditions\":" << json_escape(source.conditions)
       << ",\"confirmed\":" << (source.confirmed ? "true" : "false") << "}"
       << ",\"unlisted_packages\":" << gaps.unlisted_packages << ",\"not_assessed\":[";
    for (const auto& part : gaps.not_assessed) {
        if (&part != &gaps.not_assessed.front()) os << ',';
        os << "{\"reference\":" << json_escape(part.reference) << ",\"footprint\":" << json_escape(part.footprint)
           << ",\"reason\":" << json_escape(part.reason) << '}';
    }
    os << "],\"counts\":[";
    for (const auto& count : gaps.counts) {
        if (&count != &gaps.counts.front()) os << ',';
        os << "{\"first_type\":" << json_escape(count.rule.first_type)
           << ",\"second_type\":" << json_escape(count.rule.second_type)
           << ",\"side_gap_nm\":" << count.rule.side_gap_nm << ",\"end_gap_nm\":" << count.rule.end_gap_nm
           << ",\"assessed\":" << count.assessed << ",\"near\":" << count.near
           << ",\"violations\":" << count.violations << '}';
    }
    os << "],\"near_pairs\":[";
    for (const auto& pair : gaps.near_pairs) {
        if (&pair != &gaps.near_pairs.front()) os << ',';
        os << "{\"first_ref\":" << json_escape(pair.first_ref) << ",\"second_ref\":" << json_escape(pair.second_ref)
           << ",\"first_type\":" << json_escape(pair.first_type) << ",\"second_type\":" << json_escape(pair.second_type)
           << ",\"measured_nm\":" << pair.measured_nm << ",\"limit_nm\":" << pair.limit_nm
           << ",\"contact\":" << json_escape(pair.contact)
           << ",\"below_limit\":" << (pair.measured_nm < pair.limit_nm ? "true" : "false");
        if (pair.decoupling_conflict) {
            os << ",\"decoupling_conflict\":{\"priority\":\"decoupling\",\"capacitor\":" << json_escape(pair.capacitor)
               << ",\"supply_pin\":" << json_escape(pair.supply_pin)
               << ",\"proximity_limit_nm\":" << pair.proximity_limit_nm
               << ",\"source\":" << json_escape(pair.proximity_source) << '}';
        }
        os << '}';
    }
    os << "]},\n";
}

}  // namespace

const char* assembly_audit_class_name(AssemblyAuditClass cls) {
    switch (cls) {
        case AssemblyAuditClass::SolderHeatNear: return "solder-heat-near";
        case AssemblyAuditClass::HoleCovered: return "hole-covered";
        case AssemblyAuditClass::HoleHeadClear: return "hole-head-clear";
        case AssemblyAuditClass::CapacitorStress: return "capacitor-stress";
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
    const AssemblyPlacementAuditOptions& options,
    const PanelProfile* panel) {
    if (!options.enabled) {
        AssemblyPlacementAuditReport disabled;
        disabled.enabled = false;
        disabled.read_only = true;
        disabled.options = options;
        return disabled;
    }
    const PlacementBoard placement = extract_placement_board(pcb);
    return audit_assembly_placement(pcb, placement, options, panel);
}

AssemblyPlacementAuditReport audit_assembly_placement(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const AssemblyPlacementAuditOptions& options,
    const PanelProfile* panel) {
    AssemblyPlacementAuditReport report;
    report.enabled = options.enabled;
    report.read_only = true;
    report.options = options;
    if (!options.enabled) return report;

    if (options.assembler_profile) {
        // Audit the fitted positions. Item 328 assigns a fixed capacitor to
        // its nearest fixed supply pin. No escape space is reserved or moved.
        auto fixed = build_placer_board_from_placement(placement, pcb);
        for (auto& part : fixed.parts) part.locked = true;
        const auto regions = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb));
        const auto plan = assign_decoupling_capacitors(fixed, regions.decoupling_facts, {}, {}, 0);
        report.assembler_gaps = audit_assembler_gaps(pcb, placement, &*options.assembler_profile, &plan);
    }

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
            Shape base_shape = zone.area();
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

    // -----------------------------------------------------------------------
    // 4. capacitor-stress (plan item 334)
    // -----------------------------------------------------------------------
    if (std::isfinite(options.cap_stress_mm) && options.cap_stress_mm > 0.0) {
        const double stress_limit_um = options.cap_stress_mm * 1000.0;
        const double min_angle_deg =
            std::isfinite(options.cap_stress_angle_deg)
                ? std::clamp(options.cap_stress_angle_deg, 0.0, 90.0)
                : 0.0;
        const double min_size_mm =
            (std::isfinite(options.cap_stress_min_size_mm) && options.cap_stress_min_size_mm > 0.0)
                ? options.cap_stress_min_size_mm
                : 0.0;

        std::map<std::size_t, const KiCadFootprint*> fp_by_index;
        for (const auto& fp : pcb.footprints) {
            if (fp.top_level_index > 0) fp_by_index.emplace(fp.top_level_index, &fp);
        }

        // Collect interior board cutouts (stress-relief slots) with cached bboxes.
        std::vector<CutoutObstacle> cutouts;
        cutouts.reserve(placement.cutouts.size());
        for (const auto& cut : placement.cutouts) {
            cutouts.push_back({&cut, cut.bbox()});
        }

        // Collect break-line features from the panel profile (item 268), or smooth board-edge
        // chains split at sharp corners (> 30 deg turn) when absent. Each feature is evaluated at
        // its single nearest unblocked point so a curved edge cannot trigger on a distant chord.
        struct BreakLineFeature {
            std::vector<std::pair<Vec2, Vec2>> segments;
            Box bbox;
            std::string feature_ref;
            std::string method;
            bool direction_rule_applied = true;
            bool use_segment_tangent_only = false;
            AssemblyAuditSeverity severity = AssemblyAuditSeverity::Warning;
        };
        std::vector<BreakLineFeature> break_features;
        auto push_feature = [&](BreakLineFeature feat) {
            for (const auto& [a, b] : feat.segments) {
                feat.bbox.add(a);
                feat.bbox.add(b);
            }
            if (!feat.segments.empty()) break_features.push_back(std::move(feat));
        };

        if (panel != nullptr) {
            if (const auto* score = std::get_if<PanelVScore>(&panel->separation)) {
                for (std::size_t idx = 0; idx < score->lines_um.size(); ++idx) {
                    const Box& b = score->lines_um[idx];
                    BreakLineFeature feat;
                    feat.segments.push_back({{b.x0, b.y0}, {b.x1, b.y1}});
                    feat.feature_ref = "v_score[" + std::to_string(idx) + "]";
                    feat.method = "v_score";
                    feat.direction_rule_applied = true;
                    feat.use_segment_tangent_only = true;
                    feat.severity = AssemblyAuditSeverity::Warning;
                    push_feature(std::move(feat));
                }
            } else if (const auto* disc = std::get_if<PanelCuttingDisc>(&panel->separation)) {
                for (std::size_t idx = 0; idx < disc->lines_um.size(); ++idx) {
                    const Box& b = disc->lines_um[idx];
                    BreakLineFeature feat;
                    feat.segments.push_back({{b.x0, b.y0}, {b.x1, b.y1}});
                    feat.feature_ref = "cutting_disc[" + std::to_string(idx) + "]";
                    feat.method = "cutting_disc";
                    feat.direction_rule_applied = false;
                    feat.use_segment_tangent_only = true;
                    feat.severity = AssemblyAuditSeverity::Warning;
                    push_feature(std::move(feat));
                }
            } else {
                const auto& tabs = std::get<PanelTabs>(panel->separation);
                for (std::size_t idx = 0; idx < tabs.tabs_um.size(); ++idx) {
                    const Box& b = tabs.tabs_um[idx];
                    const Vec2 c0{b.x0, b.y0}, c1{b.x1, b.y0}, c2{b.x1, b.y1}, c3{b.x0, b.y1};
                    BreakLineFeature feat;
                    feat.segments = {{c0, c1}, {c1, c2}, {c2, c3}, {c3, c0}};
                    feat.feature_ref = "tab[" + std::to_string(idx) + "]";
                    feat.method = "tabs";
                    feat.direction_rule_applied = true;
                    feat.use_segment_tangent_only = false;
                    feat.severity = AssemblyAuditSeverity::Warning;
                    push_feature(std::move(feat));
                }
            }
        } else {
            constexpr double kSharpCornerCos = 0.8660254037844386;  // cos(30 deg)
            for (const auto& poly : placement.outlines) {
                if (poly.size() < 2) continue;
                std::vector<std::pair<Vec2, Vec2>> edges;
                edges.reserve(poly.size());
                const std::size_t n = poly.size();
                for (std::size_t idx = 0; idx < n; ++idx) {
                    const Vec2 a = poly[idx];
                    const Vec2 b = poly[(idx + 1) % n];
                    if (norm(b - a) > kZeroGap) edges.push_back({a, b});
                }
                if (edges.empty()) continue;

                std::vector<std::size_t> corners;
                const std::size_t m = edges.size();
                for (std::size_t idx = 0; idx < m; ++idx) {
                    const auto& prev = edges[(idx + m - 1) % m];
                    const auto& curr = edges[idx];
                    const Vec2 u_prev = (prev.second - prev.first) * (1.0 / norm(prev.second - prev.first));
                    const Vec2 u_curr = (curr.second - curr.first) * (1.0 / norm(curr.second - curr.first));
                    if (dot(u_prev, u_curr) < kSharpCornerCos) {
                        corners.push_back(idx);
                    }
                }
                if (corners.empty()) {
                    BreakLineFeature feat;
                    feat.segments = std::move(edges);
                    feat.feature_ref = "Edge.Cuts";
                    feat.method = "board_edge";
                    feat.direction_rule_applied = true;
                    feat.use_segment_tangent_only = false;
                    feat.severity = AssemblyAuditSeverity::Note;
                    push_feature(std::move(feat));
                } else {
                    for (std::size_t c = 0; c < corners.size(); ++c) {
                        const std::size_t start = corners[c];
                        const std::size_t stop = corners[(c + 1) % corners.size()];
                        BreakLineFeature feat;
                        std::size_t idx = start;
                        do {
                            feat.segments.push_back(edges[idx]);
                            idx = (idx + 1) % m;
                        } while (idx != stop);
                        feat.feature_ref = "Edge.Cuts";
                        feat.method = "board_edge";
                        feat.direction_rule_applied = true;
                        feat.use_segment_tangent_only = false;
                        feat.severity = AssemblyAuditSeverity::Note;
                        push_feature(std::move(feat));
                    }
                }
            }
        }

        // Collect connectors once.
        std::vector<StressConnectorInfo> connectors;
        for (const auto& part : placement.parts) {
            const auto fp_it = fp_by_index.find(part.top_level_index);
            const KiCadFootprint* fp = (fp_it != fp_by_index.end()) ? fp_it->second : nullptr;
            if (!is_stress_connector_part(part, fp, min_drill_um)) continue;
            StressConnectorInfo info;
            info.part = &part;
            for (const auto& sh : part.body_world.shapes_world) {
                info.shapes.push_back(sh);
                info.bbox.add(sh.bbox());
            }
            for (const auto& pad : part.pads) {
                if (!pad.copper_shapes_world.empty()) {
                    for (const auto& sh : pad.copper_shapes_world) {
                        info.shapes.push_back(sh);
                        info.bbox.add(sh.bbox());
                    }
                } else {
                    const double rad = 0.5 * std::max({pad.drill_um, pad.size_um.x, pad.size_um.y});
                    if (rad > kZeroGap) {
                        const Shape sh = Shape::circle(pad.position_um, rad);
                        info.shapes.push_back(sh);
                        info.bbox.add(sh.bbox());
                    }
                }
            }
            if (info.shapes.empty()) {
                for (const auto& sh : part.active_courtyard().shapes_world) {
                    info.shapes.push_back(sh);
                    info.bbox.add(sh.bbox());
                }
            }
            if (!info.shapes.empty()) connectors.push_back(std::move(info));
        }

        auto angle_triggers = [&](double ang_deg, bool dir_rule) -> bool {
            if (!dir_rule) return true;
            return ang_deg >= min_angle_deg - 1e-6;
        };

        auto is_better_stress = [](double edge_a, double ang_a, bool dir_a, const std::string& ref_a,
                                   double edge_b, double ang_b, bool dir_b, const std::string& ref_b) -> bool {
            const int bucket_a = dir_a ? ((ang_a >= 45.0 - 1e-6) ? 0 : 2) : 1;
            const int bucket_b = dir_b ? ((ang_b >= 45.0 - 1e-6) ? 0 : 2) : 1;
            if (bucket_a != bucket_b) return bucket_a < bucket_b;
            if (std::abs(edge_a - edge_b) > kZeroGap) return edge_a < edge_b;
            if (std::abs(ang_a - ang_b) > 1e-6) return ang_a > ang_b;
            return ref_a < ref_b;
        };

        for (const auto& part : placement.parts) {
            const auto fp_it = fp_by_index.find(part.top_level_index);
            const KiCadFootprint* fp = (fp_it != fp_by_index.end()) ? fp_it->second : nullptr;
            ChipCapacitorInfo cap;
            if (!extract_two_pad_chip_capacitor(part, fp, cap)) continue;
            if (min_size_mm > 0.0 && cap.body_length_mm < min_size_mm - 1e-6) continue;
            ++report.chip_capacitors_checked;

            const std::string cap_layer = (part.side == PlacementSide::Front) ? "F.Cu" : "B.Cu";

            auto emit_cap_finding = [&](const std::string& method,
                                        const std::string& sec_ref,
                                        const std::string& sec_pad,
                                        Vec2 sec_pos_um,
                                        double edge_dist_um,
                                        double center_dist_um,
                                        double ang_deg,
                                        bool dir_rule,
                                        AssemblyAuditSeverity sev) {
                AssemblyPlacementFinding f;
                f.audit_class = AssemblyAuditClass::CapacitorStress;
                f.severity = sev;
                f.refusal = false;
                f.feature_kind = method;
                f.primary_ref = part.reference;
                f.secondary_ref = sec_ref;
                f.secondary_pad = sec_pad;
                f.layer = cap_layer;
                f.primary_pos_um = cap.center_um;
                f.secondary_pos_um = sec_pos_um;
                f.measured_mm = edge_dist_um / 1000.0;
                f.center_distance_mm = center_dist_um / 1000.0;
                f.threshold_mm = options.cap_stress_mm;
                f.angle_deg = ang_deg;
                if (dir_rule) f.angle_limit_deg = min_angle_deg;
                f.part_size_mm = cap.body_length_mm;
                f.separation_method = method;
                f.limit_source = cap_stress_limit_source(options.cap_stress_mm, dir_rule);
                f.direction_rule_applied = dir_rule;

                std::string target_desc;
                if (method == "v_score") {
                    target_desc = "panel V-score line " + sec_ref;
                } else if (method == "tabs") {
                    target_desc = "panel breakaway tab " + sec_ref;
                } else if (method == "cutting_disc") {
                    target_desc = "cutting disc line " + sec_ref;
                } else if (method == "board_edge") {
                    target_desc = "possible break line " + sec_ref;
                } else if (method == "screw_hole") {
                    target_desc = "screw hole " + format_ref_pad(sec_ref, sec_pad);
                } else {
                    target_desc = "connector " + sec_ref;
                }

                std::string prefix = (method == "board_edge") ? "Note (no panel profile): chip capacitor "
                                                              : "Chip capacitor ";
                f.reason = prefix + part.reference + " (" + format_mm_fixed(cap.body_length_mm, 2) +
                           " mm) on " + cap_layer + " is " + format_mm_fixed(f.measured_mm) +
                           " mm edge (" + format_mm_fixed(*f.center_distance_mm) +
                           " mm center) from " + target_desc;
                if (dir_rule) {
                    const char* ref_dir = (method == "screw_hole") ? "tangent" : "parallel";
                    f.reason += " at " + format_mm_fixed(ang_deg, 1) + " deg from " + ref_dir +
                                " (limit " + format_mm_fixed(options.cap_stress_mm) + " mm, angle >= " +
                                format_mm_fixed(min_angle_deg, 1) + " deg; source: " + f.limit_source + "). ";
                } else {
                    f.reason += " (angle " + format_mm_fixed(ang_deg, 1) +
                                " deg; direction rule is not valid for a cutting disc; limit " +
                                format_mm_fixed(options.cap_stress_mm) + " mm; source: " + f.limit_source + "). ";
                }
                f.reason += "This is a stress risk, not a failure rate.";

                report.findings.push_back(std::move(f));
                ++report.counts.capacitor_stress;
            };

            // 4a. Nearest triggering break-line feature (from panel profile or smooth board-edge chain).
            {
                bool found = false;
                double best_edge = 1e300;
                double best_center = 1e300;
                double best_ang = 0.0;
                Vec2 best_pt{};
                const BreakLineFeature* best_feat = nullptr;

                for (const auto& feat : break_features) {
                    if (!boxes_within(cap.bbox, feat.bbox, stress_limit_um + kZeroGap)) continue;
                    bool feat_valid = false;
                    double feat_min_edge = 1e300;
                    SegmentStressHit feat_center_hit;
                    for (const auto& [sa, sb] : feat.segments) {
                        const SegmentStressHit hit = measure_unblocked_segment_stress(
                            cap, sa, sb, stress_limit_um, feat.use_segment_tangent_only, cutouts);
                        if (!hit.valid) continue;
                        feat_valid = true;
                        if (hit.edge_dist_um < feat_min_edge) feat_min_edge = hit.edge_dist_um;
                        if (!feat_center_hit.valid ||
                            hit.center_dist_um < feat_center_hit.center_dist_um - kZeroGap ||
                            (std::abs(hit.center_dist_um - feat_center_hit.center_dist_um) <= kZeroGap &&
                             hit.angle_deg > feat_center_hit.angle_deg + 1e-6)) {
                            feat_center_hit = hit;
                        }
                    }
                    if (!feat_valid || !feat_center_hit.valid) continue;
                    if (!angle_triggers(feat_center_hit.angle_deg, feat.direction_rule_applied)) continue;
                    if (!found || is_better_stress(feat_min_edge, feat_center_hit.angle_deg,
                                                   feat.direction_rule_applied, feat.feature_ref,
                                                   best_edge, best_ang,
                                                   best_feat->direction_rule_applied, best_feat->feature_ref)) {
                        found = true;
                        best_edge = feat_min_edge;
                        best_center = feat_center_hit.center_dist_um;
                        best_ang = feat_center_hit.angle_deg;
                        best_pt = feat_center_hit.closest_pt_um;
                        best_feat = &feat;
                    }
                }
                if (found && best_feat) {
                    emit_cap_finding(best_feat->method, best_feat->feature_ref, "", best_pt,
                                     best_edge, best_center, best_ang,
                                     best_feat->direction_rule_applied, best_feat->severity);
                }
            }

            // 4b. Nearest triggering screw hole.
            {
                bool found = false;
                double best_edge = 1e300;
                double best_center = 1e300;
                double best_ang = 0.0;
                const MountingHoleInfo* best_hole = nullptr;

                for (const auto& hole : mounting_holes) {
                    const Vec2 hpos = hole.pad->position_um;
                    const Box hbox{hpos.x - hole.radius_um, hpos.y - hole.radius_um,
                                   hpos.x + hole.radius_um, hpos.y + hole.radius_um};
                    if (!boxes_within(cap.bbox, hbox, stress_limit_um + kZeroGap)) continue;
                    if (segment_blocked_by_cutouts(cap.center_um, hpos, cutouts)) continue;

                    const Shape hole_sh = Shape::circle(hpos, hole.radius_um);
                    const double edge_um = dist_shapes_pair(cap.copper_shapes, {hole_sh});
                    if (edge_um >= stress_limit_um - kZeroGap) continue;

                    const Vec2 radial = cap.center_um - hpos;
                    const double c_dist = norm(radial);
                    double ang_deg = 0.0;
                    if (c_dist > kZeroGap) {
                        const double sin_a = std::clamp(std::abs(dot(cap.u_axis, radial * (1.0 / c_dist))), 0.0, 1.0);
                        ang_deg = std::asin(sin_a) * (180.0 / kPi);
                    }
                    if (!angle_triggers(ang_deg, true)) continue;
                    const std::string key = format_ref_pad(hole.part->reference, hole.pad->pad_number);
                    const std::string best_key =
                        best_hole ? format_ref_pad(best_hole->part->reference, best_hole->pad->pad_number) : "";
                    if (!found || is_better_stress(edge_um, ang_deg, true, key,
                                                   best_edge, best_ang, true, best_key)) {
                        found = true;
                        best_edge = edge_um;
                        best_center = c_dist;
                        best_ang = ang_deg;
                        best_hole = &hole;
                    }
                }
                if (found && best_hole) {
                    emit_cap_finding("screw_hole", best_hole->part->reference, best_hole->pad->pad_number,
                                     best_hole->pad->position_um, best_edge, best_center, best_ang,
                                     true, AssemblyAuditSeverity::Warning);
                }
            }

            // 4c. Nearest triggering connector.
            {
                bool found = false;
                double best_edge = 1e300;
                double best_center = 1e300;
                double best_ang = 0.0;
                Vec2 best_pt{};
                const StressConnectorInfo* best_conn = nullptr;

                for (const auto& conn : connectors) {
                    if (conn.part->reference == part.reference) continue;
                    if (!boxes_within(cap.bbox, conn.bbox, stress_limit_um + kZeroGap)) continue;

                    const double edge_um = dist_shapes_pair(cap.copper_shapes, conn.shapes);
                    if (edge_um >= stress_limit_um - kZeroGap) continue;

                    double min_c = 1e300;
                    Vec2 closest_q{conn.part->x_um, conn.part->y_um};
                    Vec2 closest_n{1.0, 0.0};
                    for (const auto& sh : conn.shapes) {
                        const auto [q, nrm] = closest_point_and_normal_on_shape(cap.center_um, sh);
                        const double d = norm(cap.center_um - q);
                        if (d < min_c) {
                            min_c = d;
                            closest_q = q;
                            closest_n = nrm;
                        }
                    }
                    if (segment_blocked_by_cutouts(cap.center_um, closest_q, cutouts)) continue;

                    const double sin_a = std::clamp(std::abs(dot(cap.u_axis, closest_n)), 0.0, 1.0);
                    const double ang_deg = std::asin(sin_a) * (180.0 / kPi);
                    if (!angle_triggers(ang_deg, true)) continue;
                    const std::string best_ref = best_conn ? best_conn->part->reference : "";
                    if (!found || is_better_stress(edge_um, ang_deg, true, conn.part->reference,
                                                   best_edge, best_ang, true, best_ref)) {
                        found = true;
                        best_edge = edge_um;
                        best_center = min_c;
                        best_ang = ang_deg;
                        best_pt = closest_q;
                        best_conn = &conn;
                    }
                }
                if (found && best_conn) {
                    emit_cap_finding("connector", best_conn->part->reference, "", best_pt,
                                     best_edge, best_center, best_ang,
                                     true, AssemblyAuditSeverity::Warning);
                }
            }
        }
    }

    // Strict deterministic sort independent of input order or thread scheduling.
    // Capacitor stress findings are ordered near and perpendicular first.
    std::sort(report.findings.begin(), report.findings.end(),
              [](const AssemblyPlacementFinding& a, const AssemblyPlacementFinding& b) {
                  if (a.audit_class != b.audit_class) return a.audit_class < b.audit_class;
                  if (a.audit_class == AssemblyAuditClass::CapacitorStress) {
                      const double ang_a = a.angle_deg.value_or(0.0);
                      const double ang_b = b.angle_deg.value_or(0.0);
                      const int bucket_a = a.direction_rule_applied ? ((ang_a >= 45.0 - 1e-6) ? 0 : 2) : 1;
                      const int bucket_b = b.direction_rule_applied ? ((ang_b >= 45.0 - 1e-6) ? 0 : 2) : 1;
                      const double neg_ang_a = -ang_a;
                      const double neg_ang_b = -ang_b;
                      return std::tie(bucket_a, a.measured_mm, neg_ang_a, a.primary_ref,
                                      a.secondary_ref, a.secondary_pad, a.feature_kind, a.layer,
                                      a.primary_pos_um.x, a.primary_pos_um.y, a.reason) <
                             std::tie(bucket_b, b.measured_mm, neg_ang_b, b.primary_ref,
                                      b.secondary_ref, b.secondary_pad, b.feature_kind, b.layer,
                                      b.primary_pos_um.x, b.primary_pos_um.y, b.reason);
                  }
                  return std::tie(a.secondary_ref, a.secondary_pad, a.primary_ref,
                                  a.primary_pad, a.feature_kind, a.layer, a.primary_pos_um.x,
                                  a.primary_pos_um.y, a.measured_mm, a.reason) <
                         std::tie(b.secondary_ref, b.secondary_pad, b.primary_ref,
                                  b.primary_pad, b.feature_kind, b.layer, b.primary_pos_um.x,
                                  b.primary_pos_um.y, b.measured_mm, b.reason);
              });

    return report;
}

std::string format_assembly_placement_audit_json(const AssemblyPlacementAuditReport& report) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    if (report.enabled && report.options.assembler_profile)
        write_assembler_gaps(os, *report.options.assembler_profile, report.assembler_gaps);
    os << "    \"chip_capacitors_checked\": " << report.chip_capacitors_checked << ",\n";
    os << "    \"counts\": {"
       << "\"capacitor_stress\":" << report.counts.capacitor_stress << ","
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
           << "\"angle_deg\":" << json_opt_num(f.angle_deg, 2) << ","
           << "\"angle_limit_deg\":" << json_opt_num(f.angle_limit_deg, 2) << ","
           << "\"center_distance_mm\":" << json_opt_num(f.center_distance_mm, 4) << ","
           << "\"class\":" << json_escape(assembly_audit_class_name(f.audit_class)) << ","
           << "\"direction_rule_applied\":" << (f.direction_rule_applied ? "true" : "false") << ","
           << "\"feature_kind\":" << json_escape(f.feature_kind) << ","
           << "\"layer\":" << json_escape(f.layer) << ","
           << "\"limit_source\":" << (f.limit_source.empty() ? "null" : json_escape(f.limit_source)) << ","
           << "\"measured_mm\":" << json_num(f.measured_mm, 4) << ","
           << "\"metric_size\":" << (f.metric_size.empty() ? "null" : json_escape(f.metric_size)) << ","
           << "\"net\":" << (f.net_name.empty() ? "null" : json_escape(f.net_name)) << ","
           << "\"part_size_mm\":" << json_opt_num(f.part_size_mm, 4) << ","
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
           << "\"separation_method\":"
           << (f.separation_method.empty() ? "null" : json_escape(f.separation_method)) << ","
           << "\"severity\":" << json_escape(assembly_audit_severity_name(f.severity)) << ","
           << "\"threshold_mm\":" << json_num(f.threshold_mm, 4)
           << "}";
    }
    if (!report.findings.empty()) os << "\n    ";
    os << "],\n";
    os << "    \"read_only\": " << (report.read_only ? "true" : "false") << ",\n";
    os << "    \"thresholds\": {"
       << "\"cap_stress_angle_deg\":" << json_num(report.options.cap_stress_angle_deg, 2) << ","
       << "\"cap_stress_min_size_mm\":" << json_num(report.options.cap_stress_min_size_mm, 4) << ","
       << "\"cap_stress_mm\":" << json_num(report.options.cap_stress_mm, 4) << ","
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
