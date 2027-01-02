// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/enclosure_dfm.hpp"

#include "board_shapes.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {

const std::array<EnclosureProcessRule, 7>& enclosure_process_rules() {
    static constexpr std::array<EnclosureProcessRule, 7> kMatrix{{
        {EnclosureProcess::FDM, "FDM", 1.2, 45.0, 0.15, 0.20, 0.0, 0.0, 0.0, 0.25},
        {EnclosureProcess::SLA, "SLA", 0.8, 60.0, 0.12, 0.15, 0.0, 0.0, 0.0, 0.15},
        {EnclosureProcess::SLS, "SLS", 1.0, 90.0, 0.12, 0.15, 0.0, 0.0, 0.0, 0.20},
        {EnclosureProcess::CNC, "CNC", 0.8, 90.0, 0.10, 0.12, 0.0, 0.0, 0.0, 0.10},
        {EnclosureProcess::SheetMetal, "SheetMetal", 0.6, 90.0, 0.10, 0.12, 0.0, 1.0, 1.0, 0.20},
        {EnclosureProcess::Silicone, "Silicone", 1.5, 90.0, 0.18, 0.25, 1.0, 0.0, 0.0, 0.30},
        {EnclosureProcess::InjectionMolding, "InjectionMolding", 1.0, 90.0, 0.15, 0.20, 1.5, 0.0, 0.0, 0.15},
    }};
    return kMatrix;
}

const EnclosureProcessRule& enclosure_process_rule(EnclosureProcess process) {
    const auto idx = static_cast<std::size_t>(process);
    const auto& all = enclosure_process_rules();
    if (idx >= all.size()) {
        throw std::invalid_argument("Unsupported enclosure manufacturing process");
    }
    return all[idx];
}

std::string_view enclosure_process_name(EnclosureProcess process) {
    return enclosure_process_rule(process).name;
}

namespace {

constexpr double kEps = 1e-12;
constexpr double kMaxCoord = 1e9;

void require_valid(bool condition, const char* message = "Invalid enclosure DFM geometry") {
    if (!condition) throw std::invalid_argument(message);
}

void require_finite(double value, const char* message = "Non-finite enclosure DFM value") {
    require_valid(std::isfinite(value) && std::abs(value) <= kMaxCoord, message);
}

void require_non_negative(double value, const char* message = "Negative enclosure DFM dimension") {
    require_finite(value, message);
    require_valid(value >= 0.0, message);
}

void require_box(const EnclosureBounds& b, const char* message = "Invalid enclosure bounding box") {
    for (int k = 0; k < 3; ++k) {
        require_finite(b[0][k], message);
        require_finite(b[1][k], message);
        require_valid(b[0][k] < b[1][k], message);
    }
}

double clean_zero(double value) {
    return value == 0.0 ? 0.0 : value;
}

EnclosurePoint box_center(const EnclosureBounds& b) {
    return {
        clean_zero(0.5 * (b[0][0] + b[1][0])),
        clean_zero(0.5 * (b[0][1] + b[1][1])),
        clean_zero(0.5 * (b[0][2] + b[1][2])),
    };
}

void record_finding(EnclosureDfmReport& report,
                    EnclosureDfmSeverity severity,
                    std::string check_id,
                    std::string feature,
                    double actual,
                    double required,
                    std::string remedy,
                    EnclosurePoint xyz_mm = {},
                    std::string unit = "mm") {
    EnclosureDfmFinding item;
    item.severity = severity;
    item.check_id = std::move(check_id);
    item.feature = std::move(feature);
    item.xyz_mm = {clean_zero(xyz_mm[0]), clean_zero(xyz_mm[1]), clean_zero(xyz_mm[2])};
    item.actual = clean_zero(actual);
    item.required = clean_zero(required);
    item.unit = std::move(unit);
    item.remedy = std::move(remedy);
    report.findings.push_back(std::move(item));
}

std::string json_quote(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (unsigned char ch : text) {
        switch (ch) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (ch < 0x20) {
                out += "\\u00";
                out.push_back(kHex[(ch >> 4) & 0x0f]);
                out.push_back(kHex[ch & 0x0f]);
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

void audit_cnc_plate_rays(EnclosureDfmReport& report, const CncPlateSpec& plate, double cutter_radius) {
    require_finite(plate.min_mm.x, "Invalid CNC plate bounds");
    require_finite(plate.min_mm.y, "Invalid CNC plate bounds");
    require_finite(plate.max_mm.x, "Invalid CNC plate bounds");
    require_finite(plate.max_mm.y, "Invalid CNC plate bounds");
    require_valid(plate.min_mm.x < plate.max_mm.x && plate.min_mm.y < plate.max_mm.y,
                  "CNC plate bounds must have positive extent");
    require_valid(!plate.probes.empty(), "CNC plate audit requires at least one ray probe");

    for (const auto& obs : plate.obstacles) {
        require_valid(!obs.id.empty(), "CNC obstacle requires a non-empty id");
        require_finite(obs.min_mm.x, "Invalid CNC obstacle bounds");
        require_finite(obs.min_mm.y, "Invalid CNC obstacle bounds");
        require_finite(obs.max_mm.x, "Invalid CNC obstacle bounds");
        require_finite(obs.max_mm.y, "Invalid CNC obstacle bounds");
        require_valid(obs.min_mm.x < obs.max_mm.x && obs.min_mm.y < obs.max_mm.y,
                      "CNC obstacle bounds must have positive extent");
    }

    static constexpr std::array<std::string_view, 4> kDirNames{"+X", "-X", "+Y", "-Y"};

    for (const auto& probe : plate.probes) {
        const double px = probe.origin_mm.x;
        const double py = probe.origin_mm.y;
        require_finite(px, "Invalid CNC probe origin");
        require_finite(py, "Invalid CNC probe origin");
        require_valid(px >= plate.min_mm.x && px <= plate.max_mm.x && py >= plate.min_mm.y && py <= plate.max_mm.y,
                      "CNC probe origin lies outside plate extents");

        for (int dir = 0; dir < 4; ++dir) {
            const double required_travel = probe.required_travel_mm[static_cast<std::size_t>(dir)];
            require_non_negative(required_travel, "Negative CNC ray travel requirement");

            const bool horizontal = dir < 2;
            const double sign = (dir % 2 == 0) ? 1.0 : -1.0;
            const double start = horizontal ? px : py;
            const double cross_coord = horizontal ? py : px;
            const double edge_coord =
                sign > 0.0 ? (horizontal ? plate.max_mm.x : plate.max_mm.y)
                           : (horizontal ? plate.min_mm.x : plate.min_mm.y);

            double free_travel = sign * (edge_coord - start) - cutter_radius;
            std::string blocker = "plate";

            for (const auto& obs : plate.obstacles) {
                const double perp_lo = horizontal ? obs.min_mm.y : obs.min_mm.x;
                const double perp_hi = horizontal ? obs.max_mm.y : obs.max_mm.x;
                const double perp_dist = std::max({0.0, perp_lo - cross_coord, cross_coord - perp_hi});
                if (perp_dist >= cutter_radius) continue;

                const double chord = std::sqrt(std::max(0.0, cutter_radius * cutter_radius - perp_dist * perp_dist));
                const double t0 = sign * ((horizontal ? obs.min_mm.x : obs.min_mm.y) - start);
                const double t1 = sign * ((horizontal ? obs.max_mm.x : obs.max_mm.y) - start);
                if (std::max(t0, t1) + chord <= 0.0) continue;

                const double contact = std::min(t0, t1) - chord;
                if (contact < free_travel) {
                    free_travel = contact;
                    blocker = obs.id;
                }
            }

            if (free_travel + kEps < required_travel) {
                std::string label = probe.id.empty() ? blocker : (probe.id + ":" + blocker);
                label += kDirNames[static_cast<std::size_t>(dir)];
                record_finding(report, EnclosureDfmSeverity::Error, "cnc_plate_ray_clearance", std::move(label),
                               free_travel, required_travel,
                               "Increase tool-path clearance or reduce end-mill cutter radius", {px, py, 0.0});
            }
        }
    }
}

long long quantize_coord(double v) {
    return std::llround(v * 1e5);
}

using Key2 = std::pair<long long, long long>;
using Key3 = std::tuple<long long, long long, long long>;

struct VerticalEdge {
    Vec2 a{};
    Vec2 b{};
    Vec2 normal{};
    Vec2 axis{};
    double radius_mm = 0.0;
};

} // namespace

bool EnclosureDfmReport::ok() const {
    return std::none_of(findings.begin(), findings.end(),
                        [](const EnclosureDfmFinding& f) { return f.severity == EnclosureDfmSeverity::Error; });
}

std::size_t EnclosureDfmReport::error_count() const {
    return static_cast<std::size_t>(std::count_if(findings.begin(), findings.end(), [](const EnclosureDfmFinding& f) {
        return f.severity == EnclosureDfmSeverity::Error;
    }));
}

std::size_t EnclosureDfmReport::warning_count() const {
    return static_cast<std::size_t>(std::count_if(findings.begin(), findings.end(), [](const EnclosureDfmFinding& f) {
        return f.severity == EnclosureDfmSeverity::Warning;
    }));
}

std::string EnclosureDfmReport::to_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(15);
    out << "{\"scope\":" << json_quote(scope) << ",\"ok\":" << (ok() ? "true" : "false")
        << ",\"errors\":" << error_count() << ",\"warnings\":" << warning_count() << ",\"findings\":[";
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i > 0) out << ',';
        const auto& f = findings[i];
        const char* sev = f.severity == EnclosureDfmSeverity::Error ? "error" : "warning";
        out << "{\"severity\":\"" << sev << "\",\"check_id\":" << json_quote(f.check_id)
            << ",\"feature\":" << json_quote(f.feature) << ",\"xyz_mm\":[" << clean_zero(f.xyz_mm[0]) << ','
            << clean_zero(f.xyz_mm[1]) << ',' << clean_zero(f.xyz_mm[2]) << "],\"actual\":" << clean_zero(f.actual)
            << ",\"required\":" << clean_zero(f.required) << ",\"unit\":" << json_quote(f.unit)
            << ",\"remedy\":" << json_quote(f.remedy) << '}';
    }
    out << "]}";
    return out.str();
}

std::string EnclosureDfmReport::to_text() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(6);
    out << "[" << scope << "] " << (ok() ? "PASS" : "FAIL") << " (" << error_count() << " errors, " << warning_count()
        << " warnings)\n";
    for (const auto& f : findings) {
        const char* sev = f.severity == EnclosureDfmSeverity::Error ? "ERROR" : "WARN";
        out << sev << " " << f.check_id << " [" << f.feature << "] at (" << clean_zero(f.xyz_mm[0]) << ", "
            << clean_zero(f.xyz_mm[1]) << ", " << clean_zero(f.xyz_mm[2]) << ") mm: actual=" << clean_zero(f.actual)
            << " required=" << clean_zero(f.required) << " " << f.unit << " — " << f.remedy << "\n";
    }
    return out.str();
}

EnclosureDfmReport audit_enclosure_dfm(EnclosureProcess process, const EnclosureDfmSpec& spec) {
    const auto& rule = enclosure_process_rule(process);
    require_non_negative(spec.min_wall_mm, "Negative wall thickness");
    require_non_negative(spec.max_overhang_deg, "Negative overhang angle");
    require_non_negative(spec.draft_deg, "Negative draft angle");
    require_non_negative(spec.bend_radius_mm, "Negative bend radius");
    require_non_negative(spec.bend_relief_mm, "Negative bend relief");

    EnclosureDfmReport report;
    report.scope = std::string(rule.name);

    if (spec.min_wall_mm + kEps < rule.min_wall_mm) {
        record_finding(report, EnclosureDfmSeverity::Error, "wall_thickness", "shell", spec.min_wall_mm,
                       rule.min_wall_mm, "Increase minimum wall thickness for selected manufacturing process");
    }
    if (spec.max_overhang_deg > rule.max_overhang_deg + kEps) {
        record_finding(report, EnclosureDfmSeverity::Warning, "overhang_angle", "shell", spec.max_overhang_deg,
                       rule.max_overhang_deg, "Add print supports, chamfers, or reorient enclosure", {}, "deg");
    }
    if (rule.min_draft_deg > 0.0 && spec.draft_deg + kEps < rule.min_draft_deg) {
        record_finding(report, EnclosureDfmSeverity::Error, "draft_angle", "shell", spec.draft_deg, rule.min_draft_deg,
                       "Add mold-release draft angle on vertical walls", {}, "deg");
    }
    if (rule.min_bend_radius_factor > 0.0) {
        const double req_bend = spec.min_wall_mm * rule.min_bend_radius_factor;
        if (spec.bend_radius_mm + kEps < req_bend) {
            record_finding(report, EnclosureDfmSeverity::Error, "bend_radius", "sheet", spec.bend_radius_mm, req_bend,
                           "Increase interior sheet-metal bend radius to at least 1x stock thickness");
        }
    }
    if (rule.min_bend_relief_factor > 0.0) {
        const double req_relief = spec.min_wall_mm * rule.min_bend_relief_factor;
        if (spec.bend_relief_mm + kEps < req_relief) {
            record_finding(report, EnclosureDfmSeverity::Error, "bend_relief", "sheet", spec.bend_relief_mm, req_relief,
                           "Widen sheet-metal bend relief notch to prevent tearing");
        }
    }

    for (const auto& boss : spec.bosses) {
        require_non_negative(boss.od_mm, "Invalid boss OD");
        require_non_negative(boss.id_mm, "Invalid boss ID");
        require_valid(boss.od_mm > 0.0 && boss.id_mm > 0.0, "Boss OD and ID must be positive");
        for (double c : boss.xyz_mm) require_finite(c, "Invalid boss coordinate");

        const double wall = 0.5 * (boss.od_mm - boss.id_mm);
        const double ratio_od = wall / boss.od_mm;
        const double ratio_id = wall / boss.id_mm;
        if (ratio_od + kEps < rule.min_boss_wall_ratio_od) {
            record_finding(report, EnclosureDfmSeverity::Error, "boss_wall_od_ratio", boss.id, ratio_od,
                           rule.min_boss_wall_ratio_od, "Increase boss outer diameter", boss.xyz_mm, "ratio");
        }
        if (ratio_id + kEps < rule.min_boss_wall_ratio_id) {
            record_finding(report, EnclosureDfmSeverity::Error, "boss_wall_id_ratio", boss.id, ratio_id,
                           rule.min_boss_wall_ratio_id, "Reduce boss bore diameter or enlarge boss OD", boss.xyz_mm,
                           "ratio");
        }
    }

    for (const auto& f : spec.fasteners) {
        require_non_negative(f.hole_mm, "Invalid fastener hole");
        require_non_negative(f.screw_mm, "Invalid fastener screw");
        require_non_negative(f.head_mm, "Invalid fastener head");
        require_non_negative(f.recess_mm, "Invalid fastener recess");
        for (double c : f.xyz_mm) require_finite(c, "Invalid fastener coordinate");

        const double shaft_clearance = 0.5 * (f.hole_mm - f.screw_mm);
        if (shaft_clearance + kEps < rule.min_hole_clearance_mm) {
            record_finding(report, EnclosureDfmSeverity::Error, "hole_clearance", f.id, shaft_clearance,
                           rule.min_hole_clearance_mm, "Enlarge fastener clearance hole diameter", f.xyz_mm);
        }
        if (f.head_mm > 0.0 || f.recess_mm > 0.0) {
            const double head_clearance = 0.5 * (f.recess_mm - f.head_mm);
            if (head_clearance + kEps < rule.min_hole_clearance_mm) {
                record_finding(report, EnclosureDfmSeverity::Error, "head_recess_clearance", f.id, head_clearance,
                               rule.min_hole_clearance_mm, "Enlarge counterbore or fastener head recess diameter",
                               f.xyz_mm);
            }
        }
    }

    if (process == EnclosureProcess::CNC) {
        const double cutter_r = spec.cnc_cutter_radius_mm;
        require_non_negative(cutter_r, "Negative CNC end-mill cutter radius");
        if (cutter_r <= 0.0) {
            record_finding(report, EnclosureDfmSeverity::Error, "cnc_invalid_cutter", "end_mill", cutter_r, 0.0,
                           "Declare a positive CNC end-mill cutter radius");
        }

        for (std::size_t i = 0; i < spec.upright_pocket_corners.size(); ++i) {
            const auto& corner = spec.upright_pocket_corners[i];
            for (double c : corner.xyz_mm) require_finite(c, "Invalid pocket corner coordinate");
            require_finite(corner.radius_mm, "Invalid pocket corner radius");
            const std::string label =
                corner.feature_id.empty() ? ("pocket_corner_" + std::to_string(i + 1)) : corner.feature_id;

            if (corner.radius_mm <= 0.0) {
                record_finding(report, EnclosureDfmSeverity::Error, "cnc_sharp_internal_corner", label,
                               corner.radius_mm, cutter_r,
                               "Unmachinable 0-radius sharp internal corner: add fillet >= end-mill cutter radius",
                               corner.xyz_mm);
            } else if (corner.radius_mm + kEps < cutter_r) {
                record_finding(report, EnclosureDfmSeverity::Error, "cnc_undersized_internal_fillet", label,
                               corner.radius_mm, cutter_r,
                               "Increase interior upright pocket corner fillet radius to at least cutter radius",
                               corner.xyz_mm);
            }
        }

        if (!spec.cnc_plate.has_value()) {
            record_finding(report, EnclosureDfmSeverity::Error, "cnc_missing_plate", "plate", 0.0, 4.0,
                           "Supply full-plate bounds and 4-ray clearance probes for CNC verification", {}, "rays");
        } else if (cutter_r > 0.0) {
            audit_cnc_plate_rays(report, *spec.cnc_plate, cutter_r);
        }
    }

    return report;
}

EnclosureDfmSpec extract_enclosure_dfm_spec(const EnclosureSolid& solid,
                                            const KiCadPcb& board,
                                            const EnclosureCodeOptions& code_options,
                                            double cnc_cutter_radius_mm,
                                            double draft_deg,
                                            double bend_radius_mm,
                                            double bend_relief_mm) {
    require_non_negative(cnc_cutter_radius_mm, "Negative CNC cutter radius");
    require_non_negative(draft_deg, "Negative draft angle");
    require_non_negative(bend_radius_mm, "Negative bend radius");
    require_non_negative(bend_relief_mm, "Negative bend relief");

    EnclosureDfmSpec spec;
    spec.min_wall_mm = solid.min_wall_mm();
    spec.draft_deg = draft_deg;
    spec.bend_radius_mm = bend_radius_mm;
    spec.bend_relief_mm = bend_relief_mm;
    spec.cnc_cutter_radius_mm = cnc_cutter_radius_mm;

    const auto& mesh = solid.body().mesh;
    const auto [lo, hi] = solid.body().verification.bounds;
    const double base_z = lo[2];

    // Group vertical boundary edges by Z interval to detect concave upright pocket corners
    // and concave cylindrical pocket fillets.
    std::map<Key2, std::vector<VerticalEdge>> z_layers;
    std::map<Key3, double> concave_fillets;

    for (const auto& face : solid.faces()) {
        if (face.count == 0 || face.first + face.count > mesh.size()) continue;

        double fz_min = 1e300;
        double fz_max = -1e300;
        for (std::size_t j = 0; j < face.count; ++j) {
            for (const auto& pt : mesh[face.first + j]) {
                fz_min = std::min(fz_min, pt[2]);
                fz_max = std::max(fz_max, pt[2]);
            }
        }

        // Overhang angle from vertical on downward-facing faces above the build plate.
        if (face.normal[2] < -1e-6 && fz_max > base_z + 1e-4) {
            const double angle_deg =
                std::asin(std::clamp(-face.normal[2], 0.0, 1.0)) * (180.0 / std::numbers::pi);
            spec.max_overhang_deg = std::max(spec.max_overhang_deg, angle_deg);
        }

        // Vertical wall faces: |nz| < 1e-6.
        if (std::abs(face.normal[2]) < 1e-6 && fz_max - fz_min > 1e-5) {
            std::vector<Vec2> bottom_pts;
            for (std::size_t j = 0; j < face.count; ++j) {
                for (const auto& pt : mesh[face.first + j]) {
                    if (std::abs(pt[2] - fz_min) < 1e-5) {
                        Vec2 xy{pt[0], pt[1]};
                        bool dup = false;
                        for (const auto& existing : bottom_pts) {
                            if (norm(existing - xy) < 1e-6) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) bottom_pts.push_back(xy);
                    }
                }
            }
            if (bottom_pts.size() < 2) continue;

            // Pick the two most distant bottom vertices as segment endpoints.
            Vec2 a = bottom_pts[0];
            Vec2 b = bottom_pts[1];
            double best_d2 = -1.0;
            for (std::size_t p = 0; p < bottom_pts.size(); ++p) {
                for (std::size_t q = p + 1; q < bottom_pts.size(); ++q) {
                    const Vec2 d = bottom_pts[q] - bottom_pts[p];
                    const double d2 = d.x * d.x + d.y * d.y;
                    if (d2 > best_d2) {
                        best_d2 = d2;
                        a = bottom_pts[p];
                        b = bottom_pts[q];
                    }
                }
            }
            if (best_d2 < 1e-12) continue;

            // Orient segment a -> b so that solid material is on the LEFT
            // (outward normal aligns with right-hand perpendicular (dy, -dx)).
            const Vec2 n_xy{face.normal[0], face.normal[1]};
            const Vec2 d = b - a;
            if (d.y * n_xy.x - d.x * n_xy.y < 0.0) std::swap(a, b);

            const Vec2 axis_xy{face.origin[0], face.origin[1]};
            z_layers[{quantize_coord(fz_min), quantize_coord(fz_max)}].push_back({a, b, n_xy, axis_xy, face.radius_mm});

            // Concave cylindrical wall (interior pocket fillet or milled bore):
            // outward normal points toward the cylinder axis.
            if (face.radius_mm > 0.0) {
                const Vec2 mid = (a + b) * 0.5;
                const Vec2 to_axis = axis_xy - mid;
                if (dot(n_xy, to_axis) > 1e-6) {
                    const Key3 key{quantize_coord(axis_xy.x), quantize_coord(axis_xy.y),
                                   quantize_coord(face.radius_mm)};
                    auto it = concave_fillets.find(key);
                    if (it == concave_fillets.end()) {
                        concave_fillets.emplace(key, fz_min);
                    } else {
                        it->second = std::min(it->second, fz_min);
                    }
                }
            }
        }
    }

    // Deduplicate sharp 0-radius concave corners across stacked Z-intervals at the same XY.
    std::map<Key2, EnclosurePoint> sharp_corners;
    for (const auto& [z_key, edges] : z_layers) {
        const double z_min = static_cast<double>(z_key.first) * 1e-5;
        std::map<Key2, std::vector<std::size_t>> outgoing;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            outgoing[{quantize_coord(edges[i].a.x), quantize_coord(edges[i].a.y)}].push_back(i);
        }
        for (const auto& e1 : edges) {
            const Key2 v_key{quantize_coord(e1.b.x), quantize_coord(e1.b.y)};
            auto it = outgoing.find(v_key);
            if (it == outgoing.end()) continue;
            const Vec2 d1 = e1.b - e1.a;
            const double l1 = norm(d1);
            if (l1 < 1e-8) continue;
            const Vec2 u1 = d1 * (1.0 / l1);

            for (std::size_t idx : it->second) {
                const auto& e2 = edges[idx];
                const Vec2 d2 = e2.b - e2.a;
                const double l2 = norm(d2);
                if (l2 < 1e-8) continue;
                const Vec2 u2 = d2 * (1.0 / l2);

                const double turn = cross(u1, u2);
                const bool both_planar = (e1.radius_mm == 0.0 && e2.radius_mm == 0.0);
                const bool sharp_planar = both_planar && turn < -1e-3;
                const bool same_axis =
                    e1.radius_mm > 0.0 && e2.radius_mm > 0.0 && norm(e1.axis - e2.axis) < 1e-4;
                const bool sharp_curved_join = !both_planar && !same_axis && turn < -0.25;

                if (sharp_planar || sharp_curved_join) {
                    auto sc_it = sharp_corners.find(v_key);
                    if (sc_it == sharp_corners.end()) {
                        sharp_corners.emplace(v_key, EnclosurePoint{e1.b.x, e1.b.y, z_min});
                    } else {
                        sc_it->second[2] = std::min(sc_it->second[2], z_min);
                    }
                }
            }
        }
    }

    std::size_t corner_idx = 0;
    for (const auto& [key, pt] : sharp_corners) {
        (void)key;
        spec.upright_pocket_corners.push_back({pt, 0.0, "sharp_corner_" + std::to_string(++corner_idx)});
    }
    std::size_t fillet_idx = 0;
    for (const auto& [key, z_min] : concave_fillets) {
        const double ax = static_cast<double>(std::get<0>(key)) * 1e-5;
        const double ay = static_cast<double>(std::get<1>(key)) * 1e-5;
        const double rad = static_cast<double>(std::get<2>(key)) * 1e-5;
        spec.upright_pocket_corners.push_back({{ax, ay, z_min}, rad, "pocket_fillet_" + std::to_string(++fillet_idx)});
    }

    // Build mounting bosses and CNC full-plate clearance specification from board bindings.
    CncPlateSpec plate;
    plate.min_mm = {lo[0], lo[1]};
    plate.max_mm = {hi[0], hi[1]};

    try {
        const auto bindings = enclosure_board_bindings(board);
        for (const auto& h : bindings.mounting_holes) {
            const double od = h.drill + 2.0 * code_options.wall_mm;
            const double id = h.drill * 0.8;
            spec.bosses.push_back({h.ref, od, id, {h.x, h.y, code_options.wall_mm}});

            const double half = 0.5 * od;
            Vec2 obs_lo{std::max(plate.min_mm.x + 1e-4, h.x - half), std::max(plate.min_mm.y + 1e-4, h.y - half)};
            Vec2 obs_hi{std::min(plate.max_mm.x - 1e-4, h.x + half), std::min(plate.max_mm.y - 1e-4, h.y + half)};
            if (obs_lo.x < obs_hi.x && obs_lo.y < obs_hi.y) {
                plate.obstacles.push_back({"boss_" + h.ref, obs_lo, obs_hi});
            }
        }
    } catch (const EnclosureCodeError&) {
        // Synthetic solids built on boards without Edge.Cuts still get full-plate bounds.
    }

    const auto point_in_obstacle = [&](Vec2 p) {
        for (const auto& obs : plate.obstacles) {
            if (p.x >= obs.min_mm.x && p.x <= obs.max_mm.x && p.y >= obs.min_mm.y && p.y <= obs.max_mm.y) {
                return true;
            }
        }
        return false;
    };
    const double dx = plate.max_mm.x - plate.min_mm.x;
    const double dy = plate.max_mm.y - plate.min_mm.y;
    Vec2 probe_pt{plate.min_mm.x + 0.5 * dx, plate.min_mm.y + 0.5 * dy};
    if (point_in_obstacle(probe_pt)) {
        const std::array<Vec2, 4> fallbacks{{
            {plate.min_mm.x + 0.25 * dx, plate.min_mm.y + 0.5 * dy},
            {plate.min_mm.x + 0.75 * dx, plate.min_mm.y + 0.5 * dy},
            {plate.min_mm.x + 0.5 * dx, plate.min_mm.y + 0.25 * dy},
            {plate.min_mm.x + 0.5 * dx, plate.min_mm.y + 0.75 * dy},
        }};
        for (const auto& cand : fallbacks) {
            if (!point_in_obstacle(cand)) {
                probe_pt = cand;
                break;
            }
        }
    }
    plate.probes.push_back({"cavity_center", probe_pt, {0.0, 0.0, 0.0, 0.0}});
    spec.cnc_plate = std::move(plate);
    return spec;
}

namespace {

struct StepRecord {
    std::string kind;
    std::string name;
    std::vector<std::string> refs;
    std::optional<EnclosurePoint> point;
    std::optional<double> radius;
};

using StepRecords = std::map<std::string, StepRecord>;

std::vector<std::string> tokenize_step_statements(std::string_view source) {
    std::vector<std::string> rows;
    std::string current;
    bool in_quote = false;
    for (std::size_t i = 0; i < source.size(); ++i) {
        char c = source[i];
        if (!in_quote && i + 1 < source.size() && source[i] == '/' && source[i + 1] == '*') {
            const auto close = source.find("*/", i + 2);
            require_valid(close != std::string_view::npos, "Unterminated STEP comment");
            i = close + 1;
            continue;
        }
        if (!in_quote && c == ';') {
            rows.push_back(std::move(current));
            current.clear();
            continue;
        }
        if (c == '\'') in_quote = !in_quote;
        if (!in_quote && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) continue;
        if (!in_quote && c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        current.push_back(c);
    }
    require_valid(!in_quote && current.empty() && !rows.empty() && rows.front() == "ISO-10303-21" &&
                      rows.back() == "END-ISO-10303-21",
                  "Malformed ISO-10303-21 STEP file");
    return rows;
}

StepRecord parse_step_record(std::string_view rhs) {
    StepRecord rec;
    const auto open = rhs.find('(');
    require_valid(open != std::string_view::npos && rhs.back() == ')', "Malformed STEP entity");
    rec.kind = std::string(rhs.substr(0, open));

    bool in_quote = false;
    for (std::size_t i = open + 1; i < rhs.size(); ++i) {
        if (rhs[i] == '\'') {
            if (in_quote && i + 1 < rhs.size() && rhs[i + 1] == '\'') {
                rec.name.push_back('\'');
                ++i;
            } else {
                in_quote = !in_quote;
            }
        } else if (in_quote) {
            rec.name.push_back(rhs[i]);
        } else if (rhs[i] == '#') {
            const auto end = rhs.find_first_not_of("0123456789", i + 1);
            require_valid(end != std::string_view::npos && end > i + 1, "Malformed STEP entity reference");
            rec.refs.emplace_back(rhs.substr(i, end - i));
            i = end - 1;
        }
    }

    if (rec.kind == "CARTESIAN_POINT" || rec.kind == "DIRECTION") {
        const auto start = rhs.rfind('(');
        require_valid(start != std::string_view::npos, "Malformed STEP 3D vector");
        std::istringstream in(std::string(rhs.substr(start + 1)));
        in.imbue(std::locale::classic());
        EnclosurePoint pt{};
        char c1 = 0, c2 = 0, c3 = 0, c4 = 0;
        if (in >> pt[0] >> c1 >> pt[1] >> c2 >> pt[2] >> c3 >> c4 && c1 == ',' && c2 == ',' && c3 == ')' && c4 == ')') {
            require_valid(in.peek() == EOF, "Unexpected trailing characters in STEP 3D vector");
            for (double v : pt) require_finite(v, "Non-finite STEP coordinate");
            rec.point = pt;
        }
    } else if (rec.kind == "CIRCLE") {
        const auto comma = rhs.rfind(',');
        if (comma != std::string_view::npos && comma + 1 < rhs.size()) {
            std::istringstream in(std::string(rhs.substr(comma + 1, rhs.size() - comma - 2)));
            in.imbue(std::locale::classic());
            double rad = 0.0;
            if (in >> rad && in.peek() == EOF) {
                require_non_negative(rad, "Invalid STEP CIRCLE radius");
                rec.radius = rad;
            }
        }
    }

    return rec;
}

struct StepExtent {
    EnclosureBounds bounds{};
    bool has_points = false;

    void include(const EnclosurePoint& p) {
        if (!has_points) {
            bounds = {p, p};
            has_points = true;
            return;
        }
        for (int k = 0; k < 3; ++k) {
            bounds[0][k] = std::min(bounds[0][k], p[k]);
            bounds[1][k] = std::max(bounds[1][k], p[k]);
        }
    }
};

EnclosureBounds compute_solid_bounds(const StepRecords& records, const StepRecord& root) {
    StepExtent extent;
    std::set<std::string> visited;
    std::vector<std::string> stack = root.refs;

    while (!stack.empty()) {
        auto id = std::move(stack.back());
        stack.pop_back();
        if (!visited.insert(id).second) continue;
        auto it = records.find(id);
        require_valid(it != records.end(), "Unresolved STEP entity reference");
        const auto& node = it->second;

        if (node.kind == "CARTESIAN_POINT") {
            require_valid(node.point.has_value(), "Missing STEP point coordinates");
            extent.include(*node.point);
        } else if (node.kind == "ORIENTED_CLOSED_SHELL" || node.kind == "CLOSED_SHELL" || node.kind == "FACE" ||
                   node.kind == "FACE_BOUND" || node.kind == "FACE_OUTER_BOUND" || node.kind == "POLY_LOOP" ||
                   node.kind == "VERTEX_POINT" || node.kind == "EDGE_LOOP" || node.kind == "ORIENTED_EDGE") {
            stack.insert(stack.end(), node.refs.begin(), node.refs.end());
        } else if (node.kind == "ADVANCED_FACE" || node.kind == "FACE_SURFACE") {
            require_valid(node.refs.size() >= 2, "Malformed STEP face");
            const auto surf_it = records.find(node.refs.back());
            require_valid(surf_it != records.end(), "Missing STEP face surface");
            const auto& kind = surf_it->second.kind;
            require_valid(kind == "PLANE" || kind == "CYLINDRICAL_SURFACE" || kind == "CONICAL_SURFACE" ||
                              kind == "SPHERICAL_SURFACE" || kind == "TOROIDAL_SURFACE",
                          "Unsupported STEP surface type");
            stack.insert(stack.end(), node.refs.begin(), node.refs.end() - 1);
        } else if (node.kind == "EDGE_CURVE") {
            require_valid(node.refs.size() >= 3, "Malformed STEP edge curve");
            const auto curve_it = records.find(node.refs.back());
            require_valid(curve_it != records.end(), "Missing STEP edge curve geometry");
            const auto& c_kind = curve_it->second.kind;
            require_valid(c_kind == "LINE" || c_kind == "CIRCLE" || c_kind == "ELLIPSE" ||
                              c_kind == "B_SPLINE_CURVE_WITH_KNOTS" || c_kind == "B_SPLINE_CURVE",
                          "Unsupported STEP curve type");
            // Traverse vertex endpoints (first two refs).
            stack.push_back(node.refs[0]);
            stack.push_back(node.refs[1]);
            // For full 360-degree circular edges (where both endpoints may coincide at a single seam
            // vertex), include the exact analytical AABB of the circle: c[k] +/- r * sqrt(1 - n[k]^2).
            if (c_kind == "CIRCLE" && curve_it->second.radius.has_value() && *curve_it->second.radius > 0.0 &&
                !curve_it->second.refs.empty()) {
                const auto plc_it = records.find(curve_it->second.refs[0]);
                if (plc_it != records.end() && !plc_it->second.refs.empty()) {
                    const auto ctr_it = records.find(plc_it->second.refs[0]);
                    if (ctr_it != records.end() && ctr_it->second.point.has_value()) {
                        EnclosurePoint n{0.0, 0.0, 1.0};
                        if (plc_it->second.refs.size() >= 2) {
                            const auto dir_it = records.find(plc_it->second.refs[1]);
                            if (dir_it != records.end() && dir_it->second.point.has_value()) {
                                const auto d = *dir_it->second.point;
                                const double len = std::hypot(d[0], d[1], d[2]);
                                if (len > kEps) n = {d[0] / len, d[1] / len, d[2] / len};
                            }
                        }
                        const auto& c = *ctr_it->second.point;
                        const double r = *curve_it->second.radius;
                        EnclosurePoint lo{}, hi{};
                        for (int k = 0; k < 3; ++k) {
                            const double span = r * std::sqrt(std::max(0.0, 1.0 - n[k] * n[k]));
                            lo[k] = c[k] - span;
                            hi[k] = c[k] + span;
                        }
                        extent.include(lo);
                        extent.include(hi);
                    }
                }
            }
        } else {
            require_valid(false, "Unsupported STEP topology entity");
        }
    }

    require_valid(extent.has_points, "STEP solid contains no vertices");
    require_box(extent.bounds, "Degenerate STEP solid bounds");
    return extent.bounds;
}

void validate_housing(const StepHousingModel& housing) {
    require_box(housing.cavity, "Invalid STEP housing cavity bounds");
    if (housing.outer_bounds.has_value()) {
        require_box(*housing.outer_bounds, "Invalid STEP housing outer bounds");
    }
    for (const auto* group : {&housing.ports, &housing.bosses, &housing.obstacles}) {
        for (const auto& [id, b] : *group) {
            require_valid(!id.empty(), "Empty STEP feature identifier");
            require_box(b, "Invalid STEP feature bounds");
        }
    }
}

} // namespace

StepHousingModel parse_step_housing(std::string_view step_ascii,
                                    const std::map<std::string, std::string>& role_map) {
    StepRecords records;
    bool in_data = false;
    for (const auto& row : tokenize_step_statements(step_ascii)) {
        if (row == "DATA") {
            in_data = true;
            continue;
        }
        if (row == "ENDSEC") {
            in_data = false;
            continue;
        }
        if (!in_data || !row.starts_with('#')) continue;
        if (row.find("LENGTH_UNIT(") != std::string::npos) {
            require_valid(row.find("SI_UNIT(.MILLI.,.METRE.)") != std::string::npos,
                          "Unsupported STEP length unit (only millimetres supported)");
        }
        const auto eq = row.find('=');
        require_valid(eq != std::string::npos && eq > 1, "Malformed STEP entity assignment");
        const bool inserted = records.emplace(row.substr(0, eq), parse_step_record(std::string_view(row).substr(eq + 1))).second;
        require_valid(inserted, "Duplicate STEP entity id");
    }

    std::set<std::string> owned_shells;
    for (const auto& [id, rec] : records) {
        (void)id;
        require_valid(rec.kind != "ITEM_DEFINED_TRANSFORMATION" && rec.kind != "MAPPED_ITEM",
                      "STEP assembly transforms are not supported; supply datums in PCB frame");
        if (rec.kind == "FACETED_BREP" || rec.kind == "MANIFOLD_SOLID_BREP" || rec.kind == "BREP_WITH_VOIDS" ||
            rec.kind == "ORIENTED_CLOSED_SHELL") {
            owned_shells.insert(rec.refs.begin(), rec.refs.end());
        }
    }

    std::map<std::string, StepExtent> features;
    std::optional<EnclosureBounds> outer_bounds;

    for (const auto& [id, rec] : records) {
        const auto role_it = role_map.find(rec.name);
        const std::string& resolved_name = (role_it != role_map.end()) ? role_it->second : rec.name;

        if (rec.kind == "BREP_WITH_VOIDS") {
            require_valid(rec.refs.size() == 2 && !features.contains("CAVITY"),
                          "BREP_WITH_VOIDS must define exactly one cavity");
            const auto inner_it = records.find(rec.refs.back());
            const auto outer_it = records.find(rec.refs.front());
            require_valid(inner_it != records.end() && outer_it != records.end(), "Missing BREP_WITH_VOIDS shell");
            require_valid(inner_it->second.kind == "ORIENTED_CLOSED_SHELL" && inner_it->second.refs.size() == 1,
                          "BREP_WITH_VOIDS void must be an ORIENTED_CLOSED_SHELL");
            const auto cavity = compute_solid_bounds(records, inner_it->second);
            const auto outer = compute_solid_bounds(records, outer_it->second);
            for (int k = 0; k < 3; ++k) {
                require_valid(outer[0][k] < cavity[0][k] && outer[1][k] > cavity[1][k],
                              "STEP void cavity must lie strictly inside outer shell");
            }
            outer_bounds = outer;
            features["CAVITY"].include(cavity[0]);
            features["CAVITY"].include(cavity[1]);
        } else if (rec.kind == "FACETED_BREP" || rec.kind == "MANIFOLD_SOLID_BREP" || rec.kind == "CLOSED_SHELL") {
            if (rec.kind == "CLOSED_SHELL" && owned_shells.contains(id)) continue;
            require_valid(!features.contains(resolved_name), "Duplicate STEP feature role");
            const auto b = compute_solid_bounds(records, rec);
            features[resolved_name].include(b[0]);
            features[resolved_name].include(b[1]);
        } else if (rec.kind == "CARTESIAN_POINT" &&
                   (resolved_name == "CAVITY" || resolved_name.starts_with("PORT:") ||
                    resolved_name.starts_with("BOSS:") || resolved_name.starts_with("BLOCK:") ||
                    resolved_name.starts_with("OBSTACLE:"))) {
            require_valid(rec.point.has_value(), "Named STEP datum point lacks coordinates");
            features[resolved_name].include(*rec.point);
        }
    }

    StepHousingModel housing;
    housing.outer_bounds = outer_bounds;
    for (const auto& [name, ext] : features) {
        if (name == "CAVITY") {
            housing.cavity = ext.bounds;
        } else if (name.starts_with("PORT:")) {
            housing.ports[name.substr(5)] = ext.bounds;
        } else if (name.starts_with("BOSS:")) {
            housing.bosses[name.substr(5)] = ext.bounds;
        } else if (name.starts_with("BLOCK:")) {
            housing.obstacles[name.substr(6)] = ext.bounds;
        } else if (name.starts_with("OBSTACLE:")) {
            housing.obstacles[name.substr(9)] = ext.bounds;
        } else {
            require_valid(false, "Unmapped STEP solid role (expected CAVITY, PORT:, BOSS:, BLOCK:, or OBSTACLE:)");
        }
    }

    validate_housing(housing);
    return housing;
}

PcbMechanicalSnapshot extract_pcb_mechanical_snapshot(const KiCadPcb& pcb, double pcb_bottom_z_mm) {
    require_finite(pcb_bottom_z_mm, "Invalid PCB Z datum");
    const auto bindings = enclosure_board_bindings(pcb);

    PcbMechanicalSnapshot snap;
    snap.board = {
        EnclosurePoint{bindings.bounds.x0, bindings.bounds.y0, pcb_bottom_z_mm},
        EnclosurePoint{bindings.bounds.x1, bindings.bounds.y1, pcb_bottom_z_mm + bindings.thickness},
    };

    for (const auto& hole : bindings.mounting_holes) {
        snap.mounting_holes[hole.ref] = {hole.x, hole.y};
    }

    const auto placement = extract_placement_board(pcb);
    std::map<std::size_t, const PlacementPart*> parts_by_idx;
    for (const auto& p : placement.parts) {
        parts_by_idx.emplace(p.top_level_index, &p);
    }

    for (const auto& fp : pcb.footprints) {
        if (fp.dnp) continue;

        PlacementPart fallback;
        fallback.reference = fp.reference;
        fallback.footprint = fp.library_id;
        const auto found = parts_by_idx.find(fp.top_level_index);
        if (found == parts_by_idx.end() || found->second->reference != fp.reference) {
            for (const auto& pad : fp.pads) {
                auto& p = fallback.pads.emplace_back();
                p.drill_um = pad.drill_um;
                p.pad_type = pad.pad_type.empty() ? "thru_hole" : pad.pad_type;
                p.net_name = pad.net_name;
            }
        }
        const auto& part =
            (found != parts_by_idx.end() && found->second->reference == fp.reference) ? *found->second : fallback;

        auto field = [&](const char* key) -> std::string {
            const auto it = part.fields.find(key);
            return it == part.fields.end() ? std::string{} : it->second;
        };

        const bool is_connector =
            !field("EnclosurePort").empty() || fp.reference.starts_with("J") ||
            (fp.reference.starts_with("P") && fp.reference.size() > 1 && fp.reference[1] >= '0' &&
             fp.reference[1] <= '9') ||
            fp.library_id.find("Connector") != std::string::npos || fp.library_id.find("USB") != std::string::npos;

        bool is_mount = false;
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            if (pad.drill_um > 0 &&
                ((field("EnclosureMount") == "yes" && pad.drill_um >= 1000) ||
                 (!is_connector && i < part.pads.size() && is_mounting_hole_placement_pad(part, part.pads[i])))) {
                is_mount = true;
                break;
            }
        }
        if (is_mount) continue;

        const Vec2 origin = fp.position_um * 0.001;
        const auto cy = part.assembly_envelope().bbox_um;
        Box xy_box;
        if (!cy.empty()) {
            xy_box = {cy.x0 * 0.001, cy.y0 * 0.001, cy.x1 * 0.001, cy.y1 * 0.001};
        }

        auto read_fields = [&](const char* key, auto&... vals) -> bool {
            std::istringstream in(field(key));
            in.imbue(std::locale::classic());
            return static_cast<bool>((in >> ... >> vals));
        };

        double height = is_connector ? 5.0 : 2.0;
        double bw = 0.0, bd = 0.0, bh = 0.0;
        if (read_fields("Height", bh) && bh > 0.0) height = bh;
        if (read_fields("EnclosureBody", bw, bd, bh) && bw > 0.0 && bd > 0.0 && bh > 0.0) {
            height = bh;
            xy_box = Box{};
            for (double dx : {-0.5 * bw, 0.5 * bw}) {
                for (double dy : {-0.5 * bd, 0.5 * bd}) {
                    xy_box.add(origin + rotate({dx, dy}, -fp.rotation_deg));
                }
            }
        }

        if (xy_box.empty()) {
            for (const auto& pad : fp.pads) {
                const Vec2 c = pad.position_um * 0.001;
                const Vec2 half = pad.size_um * 0.0005;
                xy_box.add(c - half);
                xy_box.add(c + half);
            }
            if (xy_box.empty()) {
                xy_box = Box{origin.x, origin.y, origin.x, origin.y}.inflated(is_connector ? 4.0 : 1.0);
            }
        }

        const bool back = fp.layer == "B.Cu";
        const double z0 = back ? (pcb_bottom_z_mm - height) : (pcb_bottom_z_mm + bindings.thickness);
        const double z1 = z0 + height;
        const EnclosureBounds body_bounds{EnclosurePoint{xy_box.x0, xy_box.y0, z0},
                                          EnclosurePoint{xy_box.x1, xy_box.y1, z1}};

        if (is_connector) {
            snap.connectors[fp.reference] = body_bounds;
        } else {
            snap.components[fp.reference] = body_bounds;
        }
    }

    return snap;
}

EnclosureDfmReport audit_step_pcb_drift(const StepHousingModel& housing,
                                        const PcbMechanicalSnapshot& pcb,
                                        const StepDriftOptions& options) {
    require_non_negative(options.port_alignment_tolerance_mm, "Negative port alignment tolerance");
    require_non_negative(options.boss_alignment_tolerance_mm, "Negative boss alignment tolerance");
    require_non_negative(options.component_clearance_mm, "Negative component clearance");
    validate_housing(housing);
    require_box(pcb.board, "Invalid PCB board bounds");

    EnclosureDfmReport report;
    report.scope = "STEP-Drift";

    auto check_solid = [&](const std::string& id, const EnclosureBounds& body, bool must_fit_cavity,
                           double clearance_mm, bool is_board) {
        require_box(body, "Invalid PCB feature bounds");
        const auto center = box_center(body);
        if (must_fit_cavity) {
            static constexpr std::array<const char*, 3> kBoardCodes{
                "pcb_outline_clash_x", "pcb_outline_clash_y", "pcb_outline_clash_z"};
            static constexpr std::array<const char*, 3> kCompCodes{
                "component_cavity_clash_x", "component_cavity_clash_y", "component_cavity_clash_z"};
            for (int k = 0; k < 3; ++k) {
                const double gap = std::min(body[0][k] - housing.cavity[0][k], housing.cavity[1][k] - body[1][k]);
                if (gap + kEps < clearance_mm) {
                    const double intrusion = clearance_mm - gap;
                    record_finding(report, EnclosureDfmSeverity::Error,
                                   is_board ? kBoardCodes[static_cast<std::size_t>(k)]
                                            : kCompCodes[static_cast<std::size_t>(k)],
                                   id, intrusion, clearance_mm, "Move feature inside frozen STEP cavity envelope",
                                   center);
                }
            }
        }
        for (const auto* group : {&housing.bosses, &housing.obstacles}) {
            for (const auto& [solid_id, obstacle] : *group) {
                double overlap = 1e300;
                for (int k = 0; k < 3; ++k) {
                    overlap = std::min({overlap, obstacle[1][k] - body[0][k], body[1][k] - obstacle[0][k]});
                }
                if (overlap > kEps) {
                    record_finding(report, EnclosureDfmSeverity::Error, "solid_interference", id + "/" + solid_id,
                                   overlap, 0.0, "Relocate PCB feature to clear stationary STEP solid", center);
                }
            }
        }
    };

    check_solid("PCB", pcb.board, true, 0.0, true);

    for (const auto& [ref, body] : pcb.components) {
        check_solid(ref, body, true, options.component_clearance_mm, false);
    }

    for (const auto& [ref, body] : pcb.connectors) {
        check_solid(ref, body, false, 0.0, false);
        const auto conn_center = box_center(body);
        const auto port_it = housing.ports.find(ref);
        if (port_it == housing.ports.end()) {
            record_finding(report, EnclosureDfmSeverity::Error, "missing_port_cutout", ref, 0.0, 1.0,
                           "Add matching connector cutout to enclosure or move connector to an existing port",
                           conn_center, "count");
            continue;
        }
        const auto& port = port_it->second;
        const auto port_center = box_center(port);
        const double offset_mm = std::hypot(conn_center[0] - port_center[0], conn_center[1] - port_center[1],
                                            conn_center[2] - port_center[2]);
        if (offset_mm > options.port_alignment_tolerance_mm + kEps) {
            record_finding(report, EnclosureDfmSeverity::Error, "port_misalignment", ref, offset_mm,
                           options.port_alignment_tolerance_mm,
                           "Realign PCB connector to frozen STEP housing cutout center", conn_center);
        }
        double max_excess = 0.0;
        for (int k = 0; k < 3; ++k) {
            const double excess = std::max(port[0][k] - body[0][k], body[1][k] - port[1][k]);
            max_excess = std::max(max_excess, excess);
        }
        if (max_excess > kEps) {
            record_finding(report, EnclosureDfmSeverity::Error, "port_aperture_clash", ref, max_excess, 0.0,
                           "Connector envelope overflows STEP cutout aperture; recenter or resize cutout",
                           conn_center);
        }
    }

    for (const auto& [ref, port] : housing.ports) {
        if (!pcb.connectors.contains(ref)) {
            record_finding(report, EnclosureDfmSeverity::Error, "orphaned_port_cutout", ref, 0.0, 1.0,
                           "Restore connector matching STEP cutout or plug unused port", box_center(port), "count");
        }
    }

    for (const auto& [ref, hole_xy] : pcb.mounting_holes) {
        require_finite(hole_xy.x, "Invalid mounting hole coordinate");
        require_finite(hole_xy.y, "Invalid mounting hole coordinate");
        const EnclosurePoint hole_pt{hole_xy.x, hole_xy.y, pcb.board[0][2]};
        const auto boss_it = housing.bosses.find(ref);
        if (boss_it == housing.bosses.end()) {
            record_finding(report, EnclosureDfmSeverity::Error, "missing_mounting_boss", ref, 0.0, 1.0,
                           "Provide matching enclosure standoff boss for PCB mounting hole", hole_pt, "count");
            continue;
        }
        const auto boss_center = box_center(boss_it->second);
        const double offset_mm = std::hypot(boss_center[0] - hole_xy.x, boss_center[1] - hole_xy.y);
        if (offset_mm > options.boss_alignment_tolerance_mm + kEps) {
            record_finding(report, EnclosureDfmSeverity::Error, "boss_misalignment", ref, offset_mm,
                           options.boss_alignment_tolerance_mm,
                           "Realign PCB mounting hole to frozen STEP housing standoff boss", hole_pt);
        }
    }

    for (const auto& [ref, boss] : housing.bosses) {
        if (!pcb.mounting_holes.contains(ref)) {
            record_finding(report, EnclosureDfmSeverity::Error, "orphaned_mounting_boss", ref, 0.0, 1.0,
                           "Restore PCB mounting hole matching STEP standoff boss", box_center(boss), "count");
        }
    }

    return report;
}

EnclosureDfmReport audit_step_pcb_drift(const StepHousingModel& housing,
                                        const KiCadPcb& pcb,
                                        double pcb_bottom_z_mm,
                                        const StepDriftOptions& options) {
    return audit_step_pcb_drift(housing, extract_pcb_mechanical_snapshot(pcb, pcb_bottom_z_mm), options);
}

} // namespace kr
