// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pad_via_array.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "obstacles.hpp"

namespace kr {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCopperThermalConductivityWMK = 398.0;  // CRC Handbook / Incropera & DeWitt (matches ThermalDcMaterials)
constexpr double kPadBoundaryTolUm = 0.5;
constexpr double kDefaultFallbackViaDiaUm = 600.0;
constexpr double kDefaultFallbackViaDrillUm = 300.0;
constexpr double kClearanceTolUm = 1e-6;

std::string json_text(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') o << '\\' << ch;
        else if (c == '\n') o << "\\n";
        else if (c == '\r') o << "\\r";
        else if (c == '\t') o << "\\t";
        else if (c < 0x20u)
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        else o << ch;
    }
    o << '"';
    return o.str();
}

std::string json_number(double v) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) return "0";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(9) << v;
    return o.str();
}

double quantize_coord(double v, double units_per_um) {
    if (!(units_per_um > 0.0) || !std::isfinite(units_per_um)) return v;
    return std::round(v * units_per_um) / units_per_um;
}

Vec2 quantize_vec(Vec2 p, double units_per_um) {
    return {quantize_coord(p.x, units_per_um), quantize_coord(p.y, units_per_um)};
}

std::string pad_label(const Pad& pad) {
    if (pad.ref.empty()) return pad.pin;
    if (pad.pin.empty()) return pad.ref;
    return pad.ref + "-" + pad.pin;
}

bool pad_is_undrilled_single_layer(const Board& board, const Pad& pad, int& out_layer) {
    out_layer = -1;
    if (pad.copper.empty()) return false;
    const int nl = static_cast<int>(board.layers.size());
    int sole_layer = -2;
    for (const LayerShape& cs : pad.copper) {
        if (cs.layer < 0 || cs.layer >= nl) return false;  // through-hole / all-layer / invalid
        if (sole_layer == -2) sole_layer = cs.layer;
        else if (sole_layer != cs.layer) return false;  // multi-layer pad
    }
    if (sole_layer < 0 || sole_layer >= nl) return false;

    // Exclude any pad that carries its own drill or milled slot hole in Board::pad_clearances.
    // Separate unnetted mechanical NPTH holes (pc.net < 0 && pc.copper.empty()) are enforced
    // per-candidate site via hole-to-hole clearance rather than disqualifying the whole SMD pad.
    for (const PadClearance& pc : board.pad_clearances) {
        if (pc.holes.empty()) continue;
        const bool belongs_to_pad =
            (pc.net >= 0 && pc.net == pad.net) ||
            std::any_of(pc.copper.begin(), pc.copper.end(), [&](const LayerShape& pcs) {
                if (pcs.layer >= 0 && pcs.layer != sole_layer) return false;
                return std::any_of(pad.copper.begin(), pad.copper.end(), [&](const LayerShape& cs) {
                    return dist_shape_shape(cs.shape, pcs.shape) <= kZeroGap;
                });
            });
        if (!belongs_to_pad) continue;
        for (const Shape& hole : pc.holes) {
            for (const LayerShape& cs : pad.copper) {
                if (dist_shape_shape(cs.shape, hole) <= kZeroGap) return false;
            }
        }
    }
    out_layer = sole_layer;
    return true;
}

std::vector<Vec2> convex_hull(std::vector<Vec2> pts) {
    if (pts.size() <= 1) return pts;
    std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) {
        if (std::abs(a.x - b.x) > 1e-9) return a.x < b.x;
        return a.y < b.y;
    });
    std::vector<Vec2> uniq;
    uniq.reserve(pts.size());
    for (Vec2 p : pts) {
        if (uniq.empty() || norm(p - uniq.back()) > 1e-9) uniq.push_back(p);
    }
    if (uniq.size() <= 2) return uniq;

    std::vector<Vec2> hull;
    hull.reserve(uniq.size() * 2);
    for (Vec2 p : uniq) {
        while (hull.size() >= 2 &&
               cross(hull[hull.size() - 1] - hull[hull.size() - 2], p - hull[hull.size() - 2]) <= 1e-9) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    const std::size_t lower_size = hull.size() + 1;
    for (std::size_t i = uniq.size() - 1; i-- > 0;) {
        const Vec2 p = uniq[i];
        while (hull.size() >= lower_size &&
               cross(hull[hull.size() - 1] - hull[hull.size() - 2], p - hull[hull.size() - 2]) <= 1e-9) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    if (!hull.empty()) hull.pop_back();
    return hull;
}

void collect_shape_vertices(const Shape& s, std::vector<Vec2>& out) {
    switch (s.kind) {
        case Shape::Kind::Circle: {
            constexpr int kN = 32;
            for (int i = 0; i < kN; ++i) {
                const double th = (2.0 * kPi * i) / kN;
                out.push_back({s.a.x + s.r * std::cos(th), s.a.y + s.r * std::sin(th)});
            }
            break;
        }
        case Shape::Kind::Capsule: {
            const Vec2 d = s.b - s.a;
            const double L = norm(d);
            if (L <= 1e-9) {
                constexpr int kN = 32;
                for (int i = 0; i < kN; ++i) {
                    const double th = (2.0 * kPi * i) / kN;
                    out.push_back({s.a.x + s.r * std::cos(th), s.a.y + s.r * std::sin(th)});
                }
            } else {
                const Vec2 u = d * (1.0 / L);
                const Vec2 v{-u.y, u.x};
                constexpr int kHalf = 16;
                for (int i = 0; i <= kHalf; ++i) {
                    const double th = -0.5 * kPi + (kPi * i) / kHalf;
                    const double c = std::cos(th);
                    const double sn = std::sin(th);
                    out.push_back(s.b + u * (s.r * c) + v * (s.r * sn));
                    out.push_back(s.a - u * (s.r * c) - v * (s.r * sn));
                }
            }
            break;
        }
        case Shape::Kind::Polygon:
            for (Vec2 p : s.pts) out.push_back(p);
            break;
    }
}

double canonical_angle_deg(Vec2 u) {
    double deg = std::atan2(u.y, u.x) * (180.0 / kPi);
    while (deg < -1e-9) deg += 180.0;
    while (deg >= 180.0 - 1e-9) deg -= 180.0;
    if (std::abs(deg) < 1e-9) deg = 0.0;
    return deg;
}

bool plane_contains_with_inset(const Plane& pl, Vec2 p, double inset_um) {
    if (pl.outline.size() < 3) return false;
    if (!point_in_polygon(p, pl.outline, pl.windows)) return false;
    if (dist_point_polyline_closed(p, pl.outline) < inset_um - kClearanceTolUm) return false;
    for (const auto& hole : pl.windows) {
        if (hole.size() >= 3 && dist_point_polyline_closed(p, hole) < inset_um - kClearanceTolUm) return false;
    }
    return true;
}

struct EffectivePadParams {
    bool enabled = true;
    double min_short_side_um = 2000.0;
    double pitch_um = 1200.0;
    double via_diameter_um = 0.0;
    double drill_um = 0.0;
    double plating_um = kDefaultViaPlatingUm;
    double edge_inset_um = 0.0;
    std::string span = "through";
    VippoMode vippo_mode = VippoMode::OpenHoleDisclosed;
    bool copper_filled_vippo = false;
    double target_current_a = 0.0;
    double delta_t_c = kDefaultDeltaTC;
    double ambient_c = kDefaultAmbientTC;
    double parallel_sharing_factor = 0.75;
    std::vector<std::string> target_layers;
    bool matched_explicit_rule = false;
};

bool rule_matches_pad(const PadViaRule& rule, const std::string& net_name, const Pad& pad) {
    if (!rule.net.empty() && !glob_match(rule.net, net_name)) return false;
    if (!rule.ref.empty() && !glob_match(rule.ref, pad.ref)) return false;
    if (!rule.pin.empty() && !glob_match(rule.pin, pad.pin)) return false;
    return true;
}

EffectivePadParams resolve_pad_params(const Board& board, const Pad& pad, const PadViaArrayConfig& cfg,
                                      const RouterOptions& raw_opt) {
    EffectivePadParams ep;
    ep.enabled = true;
    ep.min_short_side_um = cfg.min_short_side_mm * 1000.0;
    ep.pitch_um = cfg.pitch_mm * 1000.0;
    ep.via_diameter_um = cfg.via_diameter_mm * 1000.0;
    ep.drill_um = cfg.drill_mm * 1000.0;
    ep.plating_um = cfg.plating_um;
    ep.edge_inset_um = std::max(0.0, cfg.edge_inset_mm * 1000.0);
    ep.span = cfg.span.empty() ? "through" : cfg.span;
    ep.vippo_mode = cfg.vippo_mode;
    ep.copper_filled_vippo = cfg.copper_filled_vippo;
    ep.delta_t_c = cfg.delta_t_c > 0.0 ? cfg.delta_t_c : raw_opt.temp_rise_c;
    ep.ambient_c = cfg.ambient_c;
    ep.parallel_sharing_factor = cfg.parallel_sharing_factor;

    const std::string& net_name = board.nets[static_cast<std::size_t>(pad.net)].name;

    // Inherit declared current from RouterOptions::net_currents if present.
    double max_net_current = 0.0;
    for (const NetCurrentSpec& ncs : raw_opt.net_currents) {
        if (ncs.net != net_name) continue;
        if (!ncs.from_pin.empty() || !ncs.to_pin.empty()) {
            const std::string lbl = pad_label(pad);
            if (ncs.from_pin == lbl || ncs.to_pin == lbl) {
                max_net_current = std::max(max_net_current, ncs.current_a);
            }
        } else {
            max_net_current = std::max(max_net_current, ncs.current_a);
        }
    }
    ep.target_current_a = max_net_current;

    for (const PadViaRule& rule : cfg.rules) {
        if (!rule_matches_pad(rule, net_name, pad)) continue;
        ep.matched_explicit_rule = true;
        ep.enabled = rule.enabled;
        if (rule.min_short_side_mm) ep.min_short_side_um = *rule.min_short_side_mm * 1000.0;
        if (rule.pitch_mm) ep.pitch_um = *rule.pitch_mm * 1000.0;
        if (rule.via_diameter_mm) ep.via_diameter_um = *rule.via_diameter_mm * 1000.0;
        if (rule.drill_mm) ep.drill_um = *rule.drill_mm * 1000.0;
        if (rule.plating_um) ep.plating_um = *rule.plating_um;
        if (rule.edge_inset_mm) ep.edge_inset_um = std::max(0.0, *rule.edge_inset_mm * 1000.0);
        if (rule.span) ep.span = rule.span->empty() ? "through" : *rule.span;
        if (rule.vippo_mode) ep.vippo_mode = *rule.vippo_mode;
        if (rule.copper_filled_vippo) ep.copper_filled_vippo = *rule.copper_filled_vippo;
        if (rule.target_current_a) ep.target_current_a = *rule.target_current_a;
        if (rule.delta_t_c) ep.delta_t_c = *rule.delta_t_c;
        if (rule.ambient_c) ep.ambient_c = *rule.ambient_c;
        if (!rule.target_layers.empty()) ep.target_layers = rule.target_layers;
    }
    return ep;
}

int find_matching_padstack(const Board& board, int net, double req_dia_um, double req_drill_um,
                           ViaKind req_kind, LayerSpan req_span, bool req_plugged,
                           bool& exact_match_out) {
    exact_match_out = false;
    const int nl = static_cast<int>(board.layers.size());
    const bool explicit_size = (req_dia_um > 0.0 || req_drill_um > 0.0);
    const bool explicit_span = (req_kind != ViaKind::Through || !req_span.is_full_through(nl));

    auto span_matches = [&](const ViaPadstack& vp) {
        const LayerSpan s = resolve_via_span(board, vp);
        return s.from == req_span.from && s.to == req_span.to && vp.kind == req_kind;
    };

    // 1. Exact match on span, kind, plugged flag, and diameter/drill when requested.
    if (explicit_size || explicit_span || req_plugged) {
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            const ViaPadstack& vp = board.vias[i];
            if (!span_matches(vp)) continue;
            if (req_plugged && !vp.plugged_or_capped) continue;
            if (req_dia_um > 0.0 && std::abs(vp.diameter - req_dia_um) > 1.0) continue;
            const double vp_drill = vp.drill > 0.0 ? vp.drill : std::max(150.0, vp.diameter * 0.5);
            if (req_drill_um > 0.0 && std::abs(vp_drill - req_drill_um) > 1.0) continue;
            exact_match_out = true;
            return static_cast<int>(i);
        }
    }

    // 2. If default through-via with no explicit size, use net's default via padstack if valid.
    if (!explicit_size && !explicit_span && net >= 0 && static_cast<std::size_t>(net) < board.nets.size()) {
        const int nv = board.nets[static_cast<std::size_t>(net)].via;
        if (nv >= 0 && static_cast<std::size_t>(nv) < board.vias.size()) {
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(nv)];
            if (span_matches(vp)) {
                exact_match_out = !req_plugged || vp.plugged_or_capped;
                return nv;
            }
        }
    }

    // 3. Best-effort fallback to closest compatible existing padstack (same span first, else any through).
    int best = -1;
    double best_err = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < board.vias.size(); ++i) {
        const ViaPadstack& vp = board.vias[i];
        const LayerSpan s = resolve_via_span(board, vp);
        if (s.from > req_span.from || s.to < req_span.to) continue;
        const double target_d = req_dia_um > 0.0 ? req_dia_um : kDefaultFallbackViaDiaUm;
        const double target_h = req_drill_um > 0.0 ? req_drill_um : kDefaultFallbackViaDrillUm;
        const double vp_drill = vp.drill > 0.0 ? vp.drill : std::max(150.0, vp.diameter * 0.5);
        double err = std::abs(vp.diameter - target_d) + std::abs(vp_drill - target_h);
        if (!span_matches(vp)) err += 10000.0;
        if (req_plugged != vp.plugged_or_capped) err += 500.0;
        if (err < best_err) {
            best_err = err;
            best = static_cast<int>(i);
        }
    }
    if (best >= 0) return best;
    return board.vias.empty() ? -1 : 0;
}

PadViaManufacturingDisclosure build_disclosure(const Pad& pad, int placed_vias, double drill_um,
                                               VippoMode mode, bool copper_filled) {
    PadViaManufacturingDisclosure d;
    d.vippo_mode = mode;
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(3);
    const double drill_mm = drill_um / 1000.0;
    const std::string lbl = pad_label(pad);
    if (mode == VippoMode::FilledAndCappedVippo) {
        d.ipc4761_type = copper_filled
                             ? "IPC-4761 Type VII (copper-filled and planarized copper-capped VIPPO)"
                             : "IPC-4761 Type VII (non-conductive resin-filled and copper-capped VIPPO)";
        d.solder_wicking_risk = "mitigated_by_vippo";
        d.requires_vippo_fab_note = true;
        d.requires_stencil_reduction = false;
        s << "DISCLOSURE: Filled-and-capped VIPPO via-in-pad array (" << placed_vias << " vias, "
          << drill_mm << " mm drill) on pad " << lbl
          << " requires IPC-4761 Type VII filled and planarized copper-capped fabrication; "
             "specify VIPPO in fabrication notes and confirm fab capability and cost tier before release.";
        d.summary = s.str();
        d.checklist = {
            "Add IPC-4761 Type VII (filled and planarized copper-capped via-in-pad) callout to fab drawing.",
            "Confirm PCB fabricator minimum drill/plating and VIPPO cost tier before ordering.",
            "Verify solder paste stencil coverage matches planarized pad surface.",
        };
    } else {
        d.ipc4761_type = "IPC-4761 Type I/II (open-hole / tented via-in-pad)";
        d.solder_wicking_risk = "high";
        d.requires_vippo_fab_note = false;
        d.requires_stencil_reduction = true;
        s << "DISCLOSURE: Open-hole via-in-pad array (" << placed_vias << " vias, "
          << drill_mm << " mm drill) on pad " << lbl
          << " risks solder paste wicking through open via barrels during reflow (voiding or part tilt); "
             "review windowed stencil paste reduction and opposite-side solder-mask tenting, or upgrade to "
             "filled_and_capped_vippo (IPC-4761 Type VII).";
        d.summary = s.str();
        d.checklist = {
            "Review solder paste stencil aperture windowing / paste-coverage reduction on exposed pad.",
            "Tent or plug opposite-side via openings with solder mask to limit solder wicking.",
            "Consider switching vippo_mode to filled_and_capped_vippo (IPC-4761 Type VII) for fine-pitch QFN/LGA assembly.",
        };
    }
    return d;
}

std::string pad_via_entry_json(const PadViaArrayEntry& e) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{"
      << "\"pad_index\":" << e.pad_index
      << ",\"ref\":" << json_text(e.ref)
      << ",\"pin\":" << json_text(e.pin)
      << ",\"net\":" << json_text(e.net_name)
      << ",\"pad_layer\":" << json_text(e.pad_layer_name)
      << ",\"frame\":{"
      << "\"center_um\":[" << json_number(e.frame.center_um.x) << "," << json_number(e.frame.center_um.y) << "]"
      << ",\"u_axis\":[" << json_number(e.frame.u_axis.x) << "," << json_number(e.frame.u_axis.y) << "]"
      << ",\"v_axis\":[" << json_number(e.frame.v_axis.x) << "," << json_number(e.frame.v_axis.y) << "]"
      << ",\"extent_u_um\":" << json_number(e.frame.extent_u_um)
      << ",\"extent_v_um\":" << json_number(e.frame.extent_v_um)
      << ",\"short_side_um\":" << json_number(e.frame.short_side_um())
      << ",\"angle_deg\":" << json_number(e.frame.angle_deg)
      << "}"
      << ",\"pitch_um\":" << json_number(e.pitch_um)
      << ",\"via_diameter_um\":" << json_number(e.via_diameter_um)
      << ",\"drill_um\":" << json_number(e.drill_um)
      << ",\"span\":" << json_text(e.span_text)
      << ",\"contacted_plane_layers\":[";
    for (std::size_t i = 0; i < e.contacted_plane_layers.size(); ++i) {
        if (i) o << ',';
        o << json_text(e.contacted_plane_layers[i]);
    }
    o << "],\"grid_cols\":" << e.grid_cols
      << ",\"grid_rows\":" << e.grid_rows
      << ",\"candidate_sites\":" << e.candidate_sites
      << ",\"placed_vias\":" << e.placed_vias
      << ",\"rejections\":{"
      << "\"outside_pad_polygon\":" << e.rejections.outside_pad_polygon
      << ",\"outline_clearance\":" << e.rejections.outline_clearance
      << ",\"opposite_side_pad\":" << e.rejections.opposite_side_pad
      << ",\"drill_or_hole_clearance\":" << e.rejections.drill_or_hole_clearance
      << ",\"keepout_or_rule_area\":" << e.rejections.keepout_or_rule_area
      << ",\"foreign_copper\":" << e.rejections.foreign_copper
      << ",\"no_target_plane\":" << e.rejections.no_target_plane
      << ",\"peer_via_spacing\":" << e.rejections.peer_via_spacing
      << ",\"via_in_pad_policy\":" << e.rejections.via_in_pad_policy
      << "}"
      << ",\"vias_um\":[";
    for (std::size_t i = 0; i < e.via_positions_dsn.size(); ++i) {
        if (i) o << ',';
        o << "[" << json_number(e.via_positions_dsn[i].x) << "," << json_number(e.via_positions_dsn[i].y) << "]";
    }
    const auto& et = e.electrical_thermal;
    o << "],\"ipc2152_thermal\":{"
      << "\"resolved\":" << (et.resolved ? "true" : "false")
      << ",\"delta_t_c\":" << json_number(et.delta_t_c)
      << ",\"ambient_c\":" << json_number(et.ambient_c)
      << ",\"plating_um\":" << json_number(et.plating_um)
      << ",\"copper_filled\":" << (et.copper_filled ? "true" : "false")
      << ",\"barrel_span_length_um\":" << json_number(et.barrel_span_length_um)
      << ",\"span_source\":" << json_text(et.span_source)
      << ",\"thermal_span_length_um\":" << json_number(et.thermal_span_length_um)
      << ",\"thermal_span_layers\":" << json_text(et.thermal_span_layers)
      << ",\"barrel_area_mm2\":" << json_number(et.barrel_area_mm2)
      << ",\"single_via_ampacity_a\":" << json_number(et.single_via_ampacity_a)
      << ",\"parallel_sharing_factor\":" << json_number(et.parallel_sharing_factor)
      << ",\"array_ampacity_a\":" << json_number(et.array_ampacity_a)
      << ",\"array_ampacity_ideal_a\":" << json_number(et.array_ampacity_ideal_a)
      << ",\"single_via_dc_resistance_ohm\":" << json_number(et.single_via_dc_resistance_ohm)
      << ",\"array_dc_resistance_ohm\":"
      << (e.placed_vias > 0 && et.resolved ? json_number(et.array_dc_resistance_ohm) : "null")
      << ",\"copper_k_w_mk\":" << json_number(et.copper_k_w_mk)
      << ",\"single_via_thermal_resistance_c_per_w\":" << json_number(et.single_via_thermal_resistance_c_per_w)
      << ",\"array_thermal_resistance_c_per_w\":"
      << (e.placed_vias > 0 && et.resolved ? json_number(et.array_thermal_resistance_c_per_w) : "null")
      << ",\"target_current_a\":" << json_number(et.target_current_a)
      << ",\"required_vias\":" << et.required_vias
      << ",\"current_adequacy\":" << json_text(et.current_adequacy)
      << ",\"disclaimer\":" << json_text(et.disclaimer)
      << ",\"unresolved_reason\":" << (et.unresolved_reason.empty() ? "null" : json_text(et.unresolved_reason))
      << "}";
    const auto& d = e.disclosure;
    o << ",\"manufacturing_disclosure\":{"
      << "\"vippo_mode\":" << json_text(vippo_mode_name(d.vippo_mode))
      << ",\"ipc4761_type\":" << json_text(d.ipc4761_type)
      << ",\"solder_wicking_risk\":" << json_text(d.solder_wicking_risk)
      << ",\"requires_vippo_fab_note\":" << (d.requires_vippo_fab_note ? "true" : "false")
      << ",\"requires_stencil_reduction\":" << (d.requires_stencil_reduction ? "true" : "false")
      << ",\"summary\":" << json_text(d.summary)
      << ",\"checklist\":[";
    for (std::size_t i = 0; i < d.checklist.size(); ++i) {
        if (i) o << ',';
        o << json_text(d.checklist[i]);
    }
    o << "]}";
    if (!e.notes.empty()) {
        o << ",\"notes\":[";
        for (std::size_t i = 0; i < e.notes.size(); ++i) {
            if (i) o << ',';
            o << json_text(e.notes[i]);
        }
        o << "]";
    }
    o << "}";
    return o.str();
}

}  // namespace

const char* vippo_mode_name(VippoMode mode) {
    switch (mode) {
        case VippoMode::OpenHoleDisclosed: return "open_hole_disclosed";
        case VippoMode::FilledAndCappedVippo: return "filled_and_capped_vippo";
    }
    return "open_hole_disclosed";
}

std::optional<VippoMode> parse_vippo_mode(std::string_view name) {
    if (name == "open_hole_disclosed") return VippoMode::OpenHoleDisclosed;
    if (name == "filled_and_capped_vippo") return VippoMode::FilledAndCappedVippo;
    return std::nullopt;
}

bool parse_pad_via_span(const Board& board, std::string_view span_text,
                        LayerSpan& out_span, ViaKind& out_kind, std::string& out_error) {
    out_error.clear();
    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) {
        out_error = "board has fewer than 2 copper layers";
        return false;
    }
    if (span_text.empty() || span_text == "through") {
        out_span = {0, nl - 1};
        out_kind = ViaKind::Through;
        return true;
    }
    std::size_t sep = span_text.find(':');
    if (sep == std::string_view::npos) sep = span_text.find('-');
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= span_text.size()) {
        out_error = "span must be \"through\" or \"LAYER_A:LAYER_B\"";
        return false;
    }
    const std::string la(span_text.substr(0, sep));
    const std::string lb(span_text.substr(sep + 1));
    const int ia = board.layer_index(la);
    const int ib = board.layer_index(lb);
    if (ia < 0) {
        out_error = "unknown span start layer '" + la + "'";
        return false;
    }
    if (ib < 0) {
        out_error = "unknown span end layer '" + lb + "'";
        return false;
    }
    if (ia == ib) {
        out_error = "span start and end layers must differ";
        return false;
    }
    out_span = normalize_span(ia, ib);
    if (out_span.is_full_through(nl)) out_kind = ViaKind::Through;
    else if (out_span.touches_outer(nl)) out_kind = ViaKind::Blind;
    else out_kind = ViaKind::Buried;
    return true;
}

PadPrincipalFrame compute_pad_principal_frame(const std::vector<Shape>& shapes) {
    PadPrincipalFrame frame;
    if (shapes.empty()) return frame;

    if (shapes.size() == 1 && shapes[0].kind == Shape::Kind::Circle && shapes[0].r > 0.0) {
        frame.valid = true;
        frame.center_um = shapes[0].a;
        frame.u_axis = {1.0, 0.0};
        frame.v_axis = {0.0, 1.0};
        frame.extent_u_um = 2.0 * shapes[0].r;
        frame.extent_v_um = 2.0 * shapes[0].r;
        frame.angle_deg = 0.0;
        return frame;
    }
    if (shapes.size() == 1 && shapes[0].kind == Shape::Kind::Capsule && shapes[0].r > 0.0) {
        const Vec2 d = shapes[0].b - shapes[0].a;
        const double L = norm(d);
        Vec2 u{1.0, 0.0};
        if (L > 1e-9) u = d * (1.0 / L);
        if (u.y < -1e-12 || (std::abs(u.y) <= 1e-12 && u.x < 0.0)) u = {-u.x, -u.y};
        frame.valid = true;
        frame.center_um = (shapes[0].a + shapes[0].b) * 0.5;
        frame.u_axis = u;
        frame.v_axis = {-u.y, u.x};
        frame.extent_u_um = L + 2.0 * shapes[0].r;
        frame.extent_v_um = 2.0 * shapes[0].r;
        frame.angle_deg = canonical_angle_deg(u);
        return frame;
    }

    std::vector<Vec2> pts;
    for (const Shape& s : shapes) collect_shape_vertices(s, pts);
    const std::vector<Vec2> hull = convex_hull(std::move(pts));
    if (hull.size() < 3) return frame;

    double best_area = std::numeric_limits<double>::infinity();
    double best_parallel_len = -1.0;
    double best_angle = 360.0;
    Vec2 best_u{1.0, 0.0};

    auto evaluate_axis = [&](Vec2 raw_u) {
        const double len = norm(raw_u);
        if (len <= 1e-12) return;
        Vec2 a = raw_u * (1.0 / len);
        Vec2 b{-a.y, a.x};
        double min_a = 1e300, max_a = -1e300, min_b = 1e300, max_b = -1e300;
        for (Vec2 p : hull) {
            const double pa = dot(p, a);
            const double pb = dot(p, b);
            min_a = std::min(min_a, pa);
            max_a = std::max(max_a, pa);
            min_b = std::min(min_b, pb);
            max_b = std::max(max_b, pb);
        }
        const double ea = max_a - min_a;
        const double eb = max_b - min_b;
        const double area = ea * eb;

        // Canonicalize u along major axis (or smaller angle in [0, 90) for squares).
        Vec2 u = (eb > ea + 1e-6) ? b : a;
        if (u.y < -1e-12 || (std::abs(u.y) <= 1e-12 && u.x < 0.0)) u = {-u.x, -u.y};
        double ang = canonical_angle_deg(u);
        if (std::abs(ea - eb) <= 1e-6 && ang >= 90.0 - 1e-9) {
            u = {u.y, -u.x};
            if (u.y < -1e-12 || (std::abs(u.y) <= 1e-12 && u.x < 0.0)) u = {-u.x, -u.y};
            ang = canonical_angle_deg(u);
        }
        const Vec2 v{-u.y, u.x};

        // Measure total hull perimeter aligned with (u, v) to prefer flat sides on roundrects.
        double par_len = 0.0;
        for (std::size_t j = 0; j < hull.size(); ++j) {
            const Vec2 ed = hull[(j + 1) % hull.size()] - hull[j];
            const double el = norm(ed);
            if (el <= 1e-9) continue;
            const Vec2 eu = ed * (1.0 / el);
            if (std::abs(dot(eu, u)) > 0.9999 || std::abs(dot(eu, v)) > 0.9999) par_len += el;
        }

        const double area_tol = 1e-5 * std::max(1.0, std::min(area, best_area));
        bool better = false;
        if (area < best_area - area_tol) {
            better = true;
        } else if (std::abs(area - best_area) <= area_tol) {
            if (par_len > best_parallel_len + 1e-3) better = true;
            else if (std::abs(par_len - best_parallel_len) <= 1e-3 && ang < best_angle - 1e-6) better = true;
        }
        if (better) {
            best_area = area;
            best_parallel_len = par_len;
            best_angle = ang;
            best_u = u;
        }
    };

    evaluate_axis({1.0, 0.0});
    for (std::size_t i = 0; i < hull.size(); ++i) {
        evaluate_axis(hull[(i + 1) % hull.size()] - hull[i]);
    }

    const Vec2 u = best_u;
    const Vec2 v{-u.y, u.x};
    double min_u = 1e300, max_u = -1e300, min_v = 1e300, max_v = -1e300;
    for (Vec2 p : hull) {
        const double pu = dot(p, u);
        const double pv = dot(p, v);
        min_u = std::min(min_u, pu);
        max_u = std::max(max_u, pu);
        min_v = std::min(min_v, pv);
        max_v = std::max(max_v, pv);
    }
    frame.valid = (max_u > min_u + 1e-6 && max_v > min_v + 1e-6);
    frame.u_axis = u;
    frame.v_axis = v;
    frame.extent_u_um = max_u - min_u;
    frame.extent_v_um = max_v - min_v;
    frame.center_um = u * (0.5 * (min_u + max_u)) + v * (0.5 * (min_v + max_v));
    frame.angle_deg = canonical_angle_deg(u);
    return frame;
}

bool via_annular_ring_strictly_inside_pad(Vec2 center_um, double via_radius_um, double extra_inset_um,
                                          const std::vector<Shape>& pad_shapes) {
    if (!(via_radius_um > 0.0) || !std::isfinite(via_radius_um)) return false;
    const double req = via_radius_um + std::max(0.0, extra_inset_um) + kPadBoundaryTolUm;
    for (const Shape& s : pad_shapes) {
        bool blocked_by_hole = false;
        for (const Shape& h : s.holes) {
            if (dist_point_shape(center_um, h) < req) {
                blocked_by_hole = true;
                break;
            }
        }
        if (blocked_by_hole) continue;
        switch (s.kind) {
            case Shape::Kind::Circle:
                if (norm(center_um - s.a) + req <= s.r) return true;
                break;
            case Shape::Kind::Capsule:
                if (dist_point_segment(center_um, s.a, s.b) + req <= s.r) return true;
                break;
            case Shape::Kind::Polygon:
                if (s.pts.size() >= 3 && point_in_shape(center_um, s) &&
                    dist_point_polyline_closed(center_um, s.pts) >= req) {
                    return true;
                }
                break;
        }
    }
    return false;
}

void ensure_pad_via_padstacks(Board& board, const PadViaArrayConfig& cfg, const RouterOptions& opt) {
    if (!cfg.enabled && !opt.pad_vias) return;
    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) return;

    auto ensure_one = [&](double dia_um, double drill_um, std::string_view span_text, VippoMode mode) {
        if (dia_um <= 0.0 && drill_um <= 0.0 && (span_text.empty() || span_text == "through") &&
            mode != VippoMode::FilledAndCappedVippo) {
            return;
        }
        LayerSpan sp{0, nl - 1};
        ViaKind kind = ViaKind::Through;
        std::string err;
        if (!parse_pad_via_span(board, span_text, sp, kind, err)) return;
        const double use_dia = dia_um > 0.0 ? dia_um : kDefaultFallbackViaDiaUm;
        const double use_drill = drill_um > 0.0 ? drill_um : std::min(use_dia * 0.5, kDefaultFallbackViaDrillUm);
        if (!(use_dia > use_drill && use_drill > 0.0)) return;
        const bool plugged = (mode == VippoMode::FilledAndCappedVippo);
        bool exact = false;
        (void)find_matching_padstack(board, -1, use_dia, use_drill, kind, sp, plugged, exact);
        if (exact) return;

        ViaPadstack vp;
        std::ostringstream nm;
        nm.imbue(std::locale::classic());
        nm << "Via[0-" << (nl - 1) << "]_" << static_cast<long long>(std::llround(use_dia)) << ":"
           << static_cast<long long>(std::llround(use_drill)) << "_um_padvia";
        if (kind != ViaKind::Through) nm << "_" << sp.from << "_" << sp.to;
        if (plugged) nm << "_vippo";
        vp.name = nm.str();
        vp.diameter = use_dia;
        vp.drill = use_drill;
        vp.kind = kind;
        vp.layer_from = sp.from;
        vp.layer_to = sp.to;
        vp.top = sp.from;
        vp.bot = sp.to;
        vp.plugged_or_capped = plugged;
        board.vias.push_back(std::move(vp));
    };

    ensure_one(cfg.via_diameter_mm * 1000.0, cfg.drill_mm * 1000.0, cfg.span, cfg.vippo_mode);
    for (const PadViaRule& r : cfg.rules) {
        if (!r.enabled) continue;
        ensure_one(r.via_diameter_mm ? (*r.via_diameter_mm * 1000.0) : (cfg.via_diameter_mm * 1000.0),
                   r.drill_mm ? (*r.drill_mm * 1000.0) : (cfg.drill_mm * 1000.0),
                   r.span ? std::string_view(*r.span) : std::string_view(cfg.span),
                   r.vippo_mode ? *r.vippo_mode : cfg.vippo_mode);
    }
}

PadViaSynthesisOutput synthesize_pad_via_arrays(
    const Board& board,
    const PadViaArrayConfig& cfg,
    const RouterOptions& raw_opt,
    const PowerPlanePlanReport* planned_planes,
    const RouteResult* existing_routed) {
    PadViaSynthesisOutput output;
    if (!cfg.enabled) return output;

    PadViaArrayReport& rep = output.report;
    rep.enabled = true;
    rep.disclosure_emitted = true;

    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) {
        rep.refusals.push_back("pad via arrays require at least 2 copper layers");
        rep.manufacturing_disclosures.push_back(
            "DISCLOSURE: Pad via-array synthesis skipped because board has fewer than 2 copper layers.");
        return output;
    }

    if (board.forbid_via_in_pad) {
        rep.refusals.push_back(
            "pad via arrays refused: board forbids via-in-pad (forbid_via_in_pad is set)");
        rep.manufacturing_disclosures.push_back(
            "DISCLOSURE: Zero pad vias inserted because board.forbid_via_in_pad prohibits via-in-pad.");
        return output;
    }

    const RouterOptions opt_m = detail::with_margin(raw_opt);
    const LayerSpan all_layers{0, nl - 1};
    const double upu = board.units_per_um();
    const KiCadStackup eff_stackup = build_effective_stackup(board, raw_opt);

    // Build combined list of target planes per net from board.planes and optional planned_planes.
    std::vector<std::vector<Plane>> planes_by_net(board.nets.size());
    for (const Plane& pl : board.planes) {
        if (pl.net < 0 || static_cast<std::size_t>(pl.net) >= board.nets.size()) continue;
        if (pl.layer < 0 || pl.layer >= nl || pl.outline.size() < 3) continue;
        planes_by_net[static_cast<std::size_t>(pl.net)].push_back(pl);
    }
    if (planned_planes) {
        for (const PlannedPlaneZone& pz : planned_planes->zones) {
            if (pz.net < 0 || static_cast<std::size_t>(pz.net) >= board.nets.size() || pz.outline_dsn.size() < 3)
                continue;
            const std::vector<int> layers = pz.layers.empty() ? std::vector<int>{pz.layer} : pz.layers;
            for (int li : layers) {
                if (li < 0 || li >= nl) continue;
                Plane pl;
                pl.net = pz.net;
                pl.layer = li;
                pl.outline = pz.outline_dsn;
                pl.generated = true;
                if (!pz.family_id.empty()) {
                    for (const PlannedPlaneZone& hz : planned_planes->zones) {
                        if (hz.net == pz.net || hz.priority <= pz.priority || hz.outline_dsn.size() < 3) continue;
                        const bool hz_on_li =
                            hz.layers.empty()
                                ? (hz.layer == li)
                                : (std::find(hz.layers.begin(), hz.layers.end(), li) != hz.layers.end());
                        if (hz_on_li) pl.windows.push_back(hz.outline_dsn);
                    }
                }
                planes_by_net[static_cast<std::size_t>(pz.net)].push_back(std::move(pl));
            }
        }
    }

    // Track nets explicitly configured via high-current specs or plane specs.
    std::set<int> high_current_nets;
    for (const NetCurrentSpec& ncs : raw_opt.net_currents) {
        const int ni = board.net_index(ncs.net);
        if (ni >= 0) high_current_nets.insert(ni);
    }
    std::set<int> spec_plane_nets;
    for (const std::string& ps_str : raw_opt.plane_specs) {
        PlaneSpec ps;
        std::string err;
        if (parse_plane_spec(ps_str, ps, err)) {
            const int ni = board.net_index(ps.net_name);
            if (ni >= 0) spec_plane_nets.insert(ni);
        }
    }

    // Precompute which pads are multilayer for fast clearance classification.
    std::vector<bool> pad_multilayer(board.pads.size(), false);
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        int sole = -1;
        pad_multilayer[pi] = !pad_is_undrilled_single_layer(board, board.pads[pi], sole);
    }

    // Canonical board pad order (deterministic across threads and platforms).
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const Pad& pad = board.pads[pi];
        ++rep.pads_evaluated;
        if (pad.net < 0 || static_cast<std::size_t>(pad.net) >= board.nets.size()) continue;
        if (board.pad_place(pad) != PadPlace::OnBoard) continue;

        int pad_layer = -1;
        if (!pad_is_undrilled_single_layer(board, pad, pad_layer)) continue;

        const int net = pad.net;
        const std::string& net_name = board.nets[static_cast<std::size_t>(net)].name;
        const EffectivePadParams ep = resolve_pad_params(board, pad, cfg, raw_opt);
        if (!ep.enabled) continue;

        // Net eligibility: explicit allowlist/rule, or plane/high-current net when include_plane_nets is true.
        bool net_eligible = ep.matched_explicit_rule;
        if (!cfg.nets.empty()) {
            const bool in_allowlist = std::any_of(cfg.nets.begin(), cfg.nets.end(), [&](const std::string& pat) {
                return glob_match(pat, net_name);
            });
            if (!in_allowlist && !ep.matched_explicit_rule) continue;
            if (in_allowlist) net_eligible = true;
        }
        if (!net_eligible && cfg.include_plane_nets) {
            const bool has_other_plane = std::any_of(
                planes_by_net[static_cast<std::size_t>(net)].begin(),
                planes_by_net[static_cast<std::size_t>(net)].end(),
                [&](const Plane& pl) { return pl.layer != pad_layer; });
            if (has_other_plane || high_current_nets.count(net) > 0 || spec_plane_nets.count(net) > 0) {
                net_eligible = true;
            }
        }
        if (!net_eligible) continue;

        std::vector<Shape> pad_shapes;
        pad_shapes.reserve(pad.copper.size());
        for (const LayerShape& cs : pad.copper) {
            if (cs.layer == pad_layer) pad_shapes.push_back(cs.shape);
        }
        const PadPrincipalFrame frame = compute_pad_principal_frame(pad_shapes);
        if (!frame.valid) continue;
        if (frame.short_side_um() + 1e-6 < ep.min_short_side_um) continue;

        ++rep.pads_eligible;

        PadViaArrayEntry entry;
        entry.pad_index = static_cast<int>(pi);
        entry.ref = pad.ref;
        entry.pin = pad.pin;
        entry.net = net;
        entry.net_name = net_name;
        entry.pad_layer = pad_layer;
        entry.pad_layer_name = board.layers[static_cast<std::size_t>(pad_layer)].name;
        entry.frame = frame;
        entry.pitch_um = ep.pitch_um;

        LayerSpan req_span{0, nl - 1};
        ViaKind req_kind = ViaKind::Through;
        std::string span_err;
        if (!parse_pad_via_span(board, ep.span, req_span, req_kind, span_err)) {
            rep.refusals.push_back("pad " + pad_label(pad) + ": " + span_err);
            entry.notes.push_back("refused: " + span_err);
            entry.disclosure = build_disclosure(pad, 0, kDefaultFallbackViaDrillUm, ep.vippo_mode,
                                                ep.copper_filled_vippo);
            rep.arrays.push_back(std::move(entry));
            continue;
        }
        if (!via_touches_layer(req_span, pad_layer)) {
            const std::string msg = "via span [" + board.layers[static_cast<std::size_t>(req_span.from)].name +
                                    ":" + board.layers[static_cast<std::size_t>(req_span.to)].name +
                                    "] does not reach pad layer " + entry.pad_layer_name;
            rep.refusals.push_back("pad " + pad_label(pad) + ": " + msg);
            entry.notes.push_back("refused: " + msg);
            entry.disclosure = build_disclosure(pad, 0, kDefaultFallbackViaDrillUm, ep.vippo_mode,
                                                ep.copper_filled_vippo);
            rep.arrays.push_back(std::move(entry));
            continue;
        }

        const bool plugged = (ep.vippo_mode == VippoMode::FilledAndCappedVippo);
        bool exact_ps = false;
        const int ps_idx = find_matching_padstack(board, net, ep.via_diameter_um, ep.drill_um,
                                                  req_kind, req_span, plugged, exact_ps);
        if (ps_idx < 0 || static_cast<std::size_t>(ps_idx) >= board.vias.size()) {
            const std::string msg = "no compatible via padstack available in board.vias";
            rep.refusals.push_back("pad " + pad_label(pad) + ": " + msg);
            entry.notes.push_back("refused: " + msg);
            entry.disclosure = build_disclosure(pad, 0, kDefaultFallbackViaDrillUm, ep.vippo_mode,
                                                ep.copper_filled_vippo);
            rep.arrays.push_back(std::move(entry));
            continue;
        }

        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(ps_idx)];
        const LayerSpan raw_span = resolve_via_span(board, vp);
        const LayerSpan eff_span = effective_via_span(board, vp);
        const double via_dia = vp.diameter;
        const double via_r = 0.5 * via_dia;
        const double via_drill = vp.drill > 0.0 ? vp.drill : std::max(150.0, 0.5 * via_dia);

        if (!exact_ps && (ep.via_diameter_um > 0.0 || ep.drill_um > 0.0 || !req_span.is_full_through(nl))) {
            entry.notes.push_back("resolved to closest available board padstack '" + vp.name + "'");
        }

        entry.via_diameter_um = via_dia;
        entry.drill_um = via_drill;
        entry.padstack_index = ps_idx;
        entry.layer_from = eff_span.from;
        entry.layer_to = eff_span.to;
        entry.span_text = board.layers[static_cast<std::size_t>(eff_span.from)].name + ":" +
                          board.layers[static_cast<std::size_t>(eff_span.to)].name;

        // Check via-in-pad policy rule if active on the board.
        if (board.via_span_rules.via_in_pad.active()) {
            const ViaInPadDecision dec = evaluate_via_in_pad(
                board, pad, net, /*multilayer=*/false, vp.plugged_or_capped || plugged,
                board.via_span_rules.via_in_pad);
            if (!dec.allowed) {
                entry.rejections.via_in_pad_policy = 1;
                entry.notes.push_back("refused by board via-in-pad policy: " + dec.reason);
                rep.refusals.push_back("pad " + pad_label(pad) + ": " + dec.reason);
                entry.disclosure = build_disclosure(pad, 0, via_drill, ep.vippo_mode, ep.copper_filled_vippo);
                rep.manufacturing_disclosures.push_back(entry.disclosure.summary);
                rep.arrays.push_back(std::move(entry));
                continue;
            }
        }

        if (!(ep.pitch_um > 0.0) || !std::isfinite(ep.pitch_um)) {
            entry.notes.push_back("invalid pitch_um");
            entry.disclosure = build_disclosure(pad, 0, via_drill, ep.vippo_mode, ep.copper_filled_vippo);
            rep.arrays.push_back(std::move(entry));
            continue;
        }

        // Filter candidate target planes for this pad.
        std::vector<const Plane*> target_planes;
        for (const Plane& pl : planes_by_net[static_cast<std::size_t>(net)]) {
            if (pl.layer == pad_layer || !via_touches_layer(eff_span, pl.layer)) continue;
            if (!ep.target_layers.empty()) {
                const std::string& lname = board.layers[static_cast<std::size_t>(pl.layer)].name;
                if (std::find(ep.target_layers.begin(), ep.target_layers.end(), lname) == ep.target_layers.end())
                    continue;
            }
            target_planes.push_back(&pl);
        }

        // Generate centered grid in principal (u, v) frame.
        const double usable_u = frame.extent_u_um - 2.0 * (via_r + ep.edge_inset_um + kPadBoundaryTolUm);
        const double usable_v = frame.extent_v_um - 2.0 * (via_r + ep.edge_inset_um + kPadBoundaryTolUm);
        const int nu = (usable_u >= 0.0) ? (1 + static_cast<int>(std::floor((usable_u + 1e-6) / ep.pitch_um))) : 0;
        const int nv = (usable_v >= 0.0) ? (1 + static_cast<int>(std::floor((usable_v + 1e-6) / ep.pitch_um))) : 0;
        entry.grid_cols = nu;
        entry.grid_rows = nv;
        entry.candidate_sites = nu * nv;

        const double c_net = detail::net_clearance(board, net, opt_m);
        const double plane_inset = via_r + raw_opt.clearance_margin_um;
        std::set<int> contacted_layers;

        for (int j = 0; j < nv; ++j) {
            const double dv = (static_cast<double>(j) - 0.5 * static_cast<double>(nv - 1)) * ep.pitch_um;
            for (int i = 0; i < nu; ++i) {
                const double du = (static_cast<double>(i) - 0.5 * static_cast<double>(nu - 1)) * ep.pitch_um;
                const Vec2 raw_pos = frame.center_um + frame.u_axis * du + frame.v_axis * dv;
                const Vec2 pos = quantize_vec(raw_pos, upu);

                // 1. Full annular ring strictly inside host pad polygon.
                if (!via_annular_ring_strictly_inside_pad(pos, via_r, ep.edge_inset_um, pad_shapes)) {
                    ++entry.rejections.outside_pad_polygon;
                    continue;
                }

                const Shape via_circle = Shape::circle(pos, via_r);
                const Shape drill_circle = Shape::circle(pos, 0.5 * via_drill);

                // 2. Board outline and cutouts.
                bool ok_outline = true;
                if (!board.boundaries.empty()) {
                    if (!board.inside_outline(pos) ||
                        board.dist_to_outline(pos) < via_r + opt_m.edge_clearance_um - kClearanceTolUm) {
                        ok_outline = false;
                    }
                }
                if (ok_outline) {
                    for (const Shape& cut : board.cutouts) {
                        if (dist_shape_shape(via_circle, cut) < opt_m.edge_clearance_um - kClearanceTolUm) {
                            ok_outline = false;
                            break;
                        }
                    }
                }
                if (!ok_outline) {
                    ++entry.rejections.outline_clearance;
                    continue;
                }

                // 3. Full-stackup clearance against opposite-side pads, foreign pads, and PTH pads.
                bool hit_opp_pad = false;
                bool hit_drill = false;
                bool hit_foreign = false;
                for (std::size_t oi = 0; oi < board.pads.size(); ++oi) {
                    if (oi == pi) continue;
                    const Pad& op = board.pads[oi];
                    const bool op_multi = pad_multilayer[oi];
                    for (const LayerShape& ocs : op.copper) {
                        const LayerSpan ospan = (ocs.layer < 0) ? all_layers : LayerSpan{ocs.layer, ocs.layer};
                        const bool cu_ov = spans_overlap(eff_span, ospan);
                        const bool dr_ov = spans_overlap(raw_span, ospan);
                        if (!cu_ov && !dr_ov) continue;
                        const bool is_other_side = (ocs.layer < 0 || ocs.layer != pad_layer);
                        if (op.net == net) {
                            if (op_multi) {
                                if (cu_ov && dist_shape_shape(via_circle, ocs.shape) < 1.0) {
                                    hit_drill = true;
                                    break;
                                }
                            } else if (is_other_side) {
                                // Never poke a via into or encroach on an opposite-side SMD pad.
                                if (cu_ov && dist_shape_shape(via_circle, ocs.shape) < c_net - kClearanceTolUm) {
                                    hit_opp_pad = true;
                                    break;
                                }
                            }
                        } else {
                            const double need_cu = std::max(c_net, detail::net_clearance(board, op.net, opt_m));
                            if (cu_ov && dist_shape_shape(via_circle, ocs.shape) < need_cu - kClearanceTolUm) {
                                if (is_other_side) hit_opp_pad = true;
                                else hit_foreign = true;
                                break;
                            }
                            if (dr_ov && via_drill > 0.0 &&
                                dist_shape_shape(drill_circle, ocs.shape) < opt_m.hole_clearance_um - kClearanceTolUm) {
                                if (is_other_side) hit_opp_pad = true;
                                else hit_drill = true;
                                break;
                            }
                        }
                    }
                    if (hit_opp_pad || hit_drill || hit_foreign) break;
                }
                if (hit_opp_pad) {
                    ++entry.rejections.opposite_side_pad;
                    continue;
                }
                if (hit_drill) {
                    ++entry.rejections.drill_or_hole_clearance;
                    continue;
                }
                if (hit_foreign) {
                    ++entry.rejections.foreign_copper;
                    continue;
                }

                // 4. Pad clearances and drilled/slotted pad holes.
                for (const PadClearance& pc : board.pad_clearances) {
                    const double hgap = opt_m.hole_gap(pc.net == net);
                    for (const Shape& hole : pc.holes) {
                        if (dist_point_shape(pos, hole) < 0.5 * via_drill + hgap - kClearanceTolUm) {
                            hit_drill = true;
                            break;
                        }
                        if (pc.net != net) {
                            const double need = std::max(pc.floor + opt_m.clearance_margin_um,
                                                         detail::pad_hole_clearance(pc, opt_m));
                            if (dist_shape_shape(via_circle, hole) < need - kClearanceTolUm) {
                                hit_drill = true;
                                break;
                            }
                        }
                    }
                    if (hit_drill) break;
                    if (pc.net != net) {
                        const double need = std::max(pc.floor + opt_m.clearance_margin_um,
                                                     std::max(c_net, detail::net_clearance(board, pc.net, opt_m)));
                        for (const LayerShape& pcs : pc.copper) {
                            const LayerSpan pspan = (pcs.layer < 0) ? all_layers : LayerSpan{pcs.layer, pcs.layer};
                            if (!spans_overlap(eff_span, pspan)) continue;
                            if (dist_shape_shape(via_circle, pcs.shape) < need - kClearanceTolUm) {
                                if (pcs.layer < 0 || pcs.layer != pad_layer) hit_opp_pad = true;
                                else hit_foreign = true;
                                break;
                            }
                        }
                    }
                    if (hit_opp_pad || hit_foreign) break;
                }
                if (hit_opp_pad) {
                    ++entry.rejections.opposite_side_pad;
                    continue;
                }
                if (hit_drill) {
                    ++entry.rejections.drill_or_hole_clearance;
                    continue;
                }
                if (hit_foreign) {
                    ++entry.rejections.foreign_copper;
                    continue;
                }

                // 5. Keepouts and rule areas.
                bool hit_keepout = false;
                for (const Keepout& ko : board.keepouts) {
                    if (ko.kind == Keepout::Kind::Wire) continue;
                    if (ko.kind == Keepout::Kind::Mask && ko.claimable) continue;
                    const LayerSpan kspan = (ko.layer < 0) ? all_layers : LayerSpan{ko.layer, ko.layer};
                    if (!spans_overlap(eff_span, kspan) && !spans_overlap(raw_span, kspan)) continue;
                    if (ko.is_hole) {
                        if (dist_shape_shape(drill_circle, ko.shape) < opt_m.hole_gap(false) - kClearanceTolUm ||
                            dist_shape_shape(via_circle, ko.shape) < std::max(c_net, opt_m.hole_clearance_um) - kClearanceTolUm) {
                            hit_drill = true;
                            break;
                        }
                        continue;
                    }
                    if (ko.kind == Keepout::Kind::Mask) {
                        if (ko.allowed_net == net && net >= 0) continue;
                        const double need = std::max(std::max(0.0, ko.clearance), ko.via_clearance) +
                                            opt_m.clearance_margin_um;
                        if (spans_overlap(eff_span, kspan) &&
                            dist_shape_shape(via_circle, ko.shape) < need - kClearanceTolUm) {
                            hit_keepout = true;
                            break;
                        }
                        continue;
                    }
                    if (ko.allowed_net == net && net >= 0) continue;
                    double need = (ko.source == Keepout::Source::RuleArea) ? opt_m.clearance_margin_um : c_net;
                    if (ko.allowed_net >= 0) need = std::max(need, detail::net_clearance(board, ko.allowed_net, opt_m));
                    if (dist_shape_shape(via_circle, ko.shape) < need - kClearanceTolUm) {
                        hit_keepout = true;
                        break;
                    }
                }
                if (hit_drill) {
                    ++entry.rejections.drill_or_hole_clearance;
                    continue;
                }
                if (hit_keepout) {
                    ++entry.rejections.keepout_or_rule_area;
                    continue;
                }

                // 6. Foreign fixed wires, fixed vias, and optional existing routed copper.
                for (const FixedWire& fw : board.fixed_wires) {
                    if (fw.net == net || fw.pts.size() < 2) continue;
                    const LayerSpan wspan{fw.layer, fw.layer};
                    const bool cu_ov = spans_overlap(eff_span, wspan);
                    const bool dr_ov = spans_overlap(raw_span, wspan);
                    if (!cu_ov && !dr_ov) continue;
                    const double need_cu = std::max(c_net, detail::net_clearance(board, fw.net, opt_m));
                    for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                        const Shape seg = Shape::capsule(fw.pts[k], fw.pts[k + 1], 0.5 * fw.width);
                        if ((cu_ov && dist_shape_shape(via_circle, seg) < need_cu - kClearanceTolUm) ||
                            (dr_ov && via_drill > 0.0 &&
                             dist_shape_shape(drill_circle, seg) < opt_m.hole_clearance_um - kClearanceTolUm)) {
                            hit_foreign = true;
                            break;
                        }
                    }
                    if (hit_foreign) break;
                }
                if (!hit_foreign) {
                    for (const FixedVia& fv : board.fixed_vias) {
                        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
                        const ViaPadstack& fvp = board.vias[static_cast<std::size_t>(fv.padstack)];
                        const LayerSpan fraw = resolve_via_span(board, fv);
                        const LayerSpan feff = effective_via_span(board, fv);
                        const double fv_r = 0.5 * fvp.diameter;
                        const double fv_drill = fvp.drill > 0.0 ? fvp.drill : std::max(150.0, 0.5 * fvp.diameter);
                        const double d = norm(pos - fv.pos);
                        if (spans_overlap(raw_span, fraw) && via_drill > 0.0 && fv_drill > 0.0 &&
                            d < 0.5 * (via_drill + fv_drill) + opt_m.hole_gap(fv.net == net) - kClearanceTolUm) {
                            hit_drill = true;
                            break;
                        }
                        if (spans_overlap(eff_span, feff)) {
                            if (fv.net == net) {
                                if (d < via_r + fv_r + 1e-3) {
                                    hit_drill = true;
                                    break;
                                }
                            } else {
                                const double need_cu = std::max(c_net, detail::net_clearance(board, fv.net, opt_m));
                                if (d < via_r + fv_r + need_cu - kClearanceTolUm) {
                                    hit_foreign = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (!hit_foreign && !hit_drill && existing_routed) {
                    for (std::size_t oni = 0; oni < existing_routed->nets.size(); ++oni) {
                        const bool same_net = (static_cast<int>(oni) == net);
                        const double need_cu = same_net
                                                   ? 0.0
                                                   : std::max(c_net, detail::net_clearance(board, static_cast<int>(oni), opt_m));
                        if (!same_net) {
                            for (const RoutedWire& rw : existing_routed->nets[oni].wires) {
                                const LayerSpan wspan{rw.layer, rw.layer};
                                if (!spans_overlap(eff_span, wspan) && !spans_overlap(raw_span, wspan)) continue;
                                for (std::size_t k = 0; k + 1 < rw.pts.size(); ++k) {
                                    const Shape seg = Shape::capsule(rw.pts[k], rw.pts[k + 1], 0.5 * rw.width);
                                    if ((spans_overlap(eff_span, wspan) &&
                                         dist_shape_shape(via_circle, seg) < need_cu - kClearanceTolUm) ||
                                        (spans_overlap(raw_span, wspan) &&
                                         dist_shape_shape(drill_circle, seg) < opt_m.hole_clearance_um - kClearanceTolUm)) {
                                        hit_foreign = true;
                                        break;
                                    }
                                }
                                if (hit_foreign) break;
                            }
                        }
                        if (hit_foreign) break;
                        for (const RoutedVia& rv : existing_routed->nets[oni].vias) {
                            if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= board.vias.size()) continue;
                            const ViaPadstack& rvp = board.vias[static_cast<std::size_t>(rv.padstack)];
                            const LayerSpan rraw = resolve_via_span(board, rvp);
                            const LayerSpan reff = effective_via_span(board, rvp);
                            const double rv_r = 0.5 * rvp.diameter;
                            const double rv_drill = rvp.drill > 0.0 ? rvp.drill : std::max(150.0, 0.5 * rvp.diameter);
                            const double d = norm(pos - rv.pos);
                            if (spans_overlap(raw_span, rraw) &&
                                d < 0.5 * (via_drill + rv_drill) + opt_m.hole_gap(same_net) - kClearanceTolUm) {
                                hit_drill = true;
                                break;
                            }
                            if (spans_overlap(eff_span, reff)) {
                                if (same_net) {
                                    if (d < via_r + rv_r + 1e-3) {
                                        hit_drill = true;
                                        break;
                                    }
                                } else if (d < via_r + rv_r + need_cu - kClearanceTolUm) {
                                    hit_foreign = true;
                                    break;
                                }
                            }
                        }
                        if (hit_foreign || hit_drill) break;
                    }
                }
                if (hit_drill) {
                    ++entry.rejections.drill_or_hole_clearance;
                    continue;
                }
                if (hit_foreign) {
                    ++entry.rejections.foreign_copper;
                    continue;
                }

                // 7. Peer spacing against all previously accepted pad vias (same pad and cross-pad).
                bool hit_peer = false;
                for (const SynthesizedPadVia& prev : output.vias) {
                    const LayerSpan praw{prev.layer_from, prev.layer_to};
                    const double d = norm(pos - prev.pos_dsn);
                    if (spans_overlap(raw_span, praw) &&
                        d < 0.5 * (via_drill + prev.drill_um) + opt_m.hole_gap(prev.net == net) - kClearanceTolUm) {
                        hit_peer = true;
                        break;
                    }
                    if (spans_overlap(eff_span, praw)) {
                        if (prev.net == net) {
                            if (d < via_r + 0.5 * prev.diameter_um + 1.0) {
                                hit_peer = true;
                                break;
                            }
                        } else {
                            const double need_cu = std::max(c_net, detail::net_clearance(board, prev.net, opt_m));
                            if (d < via_r + 0.5 * prev.diameter_um + need_cu - kClearanceTolUm) {
                                hit_peer = true;
                                break;
                            }
                        }
                    }
                }
                if (hit_peer) {
                    ++entry.rejections.peer_via_spacing;
                    continue;
                }

                // 8. Target-plane copper contact verification.
                std::vector<int> site_planes;
                for (const Plane* pl : target_planes) {
                    if (!plane_contains_with_inset(*pl, pos, plane_inset)) continue;
                    if (raw_opt.dru_engine != nullptr) {
                        const std::string& lname = board.layers[static_cast<std::size_t>(pl->layer)].name;
                        const int dru_l = raw_opt.dru_engine->layer_index(lname);
                        const int dru_n = raw_opt.dru_engine->net_index(net_name);
                        if (dru_l >= 0 && raw_opt.dru_engine->is_pour_blocked_at({pos.x, -pos.y}, plane_inset, dru_l, dru_n)) {
                            continue;
                        }
                    }
                    site_planes.push_back(pl->layer);
                }
                if (cfg.require_target_plane && site_planes.empty()) {
                    ++entry.rejections.no_target_plane;
                    continue;
                }

                // 9. Exact verifier gate on candidate via (catches DRU rules, custom hole scopes, via-in-pad rules).
                {
                    RouteResult trial;
                    trial.nets.resize(board.nets.size());
                    trial.nets[static_cast<std::size_t>(net)].vias.push_back({ps_idx, pos});
                    if (!detail::verify_routes_raw(board, trial, opt_m).empty()) {
                        ++entry.rejections.keepout_or_rule_area;
                        continue;
                    }
                }

                // Candidate accepted!
                for (int li : site_planes) contacted_layers.insert(li);
                entry.via_positions_dsn.push_back(pos);
                output.vias.push_back({net, static_cast<int>(pi), ps_idx, pos, via_dia, via_drill,
                                       vp.kind, eff_span.from, eff_span.to, vp.plugged_or_capped || plugged});
            }
        }

        entry.placed_vias = static_cast<int>(entry.via_positions_dsn.size());
        for (int li : contacted_layers) {
            entry.contacted_plane_layers.push_back(board.layers[static_cast<std::size_t>(li)].name);
        }

        // Compute Item 533 IPC-2152 via-barrel ampacity and 1D axial thermal-resistance estimate.
        {
            auto& et = entry.electrical_thermal;
            et.delta_t_c = ep.delta_t_c;
            et.ambient_c = ep.ambient_c;
            et.plating_um = ep.plating_um;
            et.copper_filled = (ep.vippo_mode == VippoMode::FilledAndCappedVippo && ep.copper_filled_vippo);
            et.parallel_sharing_factor = ep.parallel_sharing_factor;
            et.target_current_a = ep.target_current_a;
            et.copper_k_w_mk = kCopperThermalConductivityWMK;

            const std::string& from_l = board.layers[static_cast<std::size_t>(eff_span.from)].name;
            const std::string& to_l = board.layers[static_cast<std::size_t>(eff_span.to)].name;
            ViaBarrelSpec spec = make_via_barrel_spec(eff_stackup, from_l, to_l, via_drill, ep.plating_um);
            spec.copper_filled = et.copper_filled;

            CurrentSizingConfig scfg;
            scfg.model = SizingModel::Ipc2152Universal;
            scfg.delta_t_c = ep.delta_t_c;
            scfg.ambient_temp_c = ep.ambient_c;

            const ViaBarrelAmpacityResult amp = via_barrel_ampacity_a(spec, scfg);
            et.barrel_span_length_um = spec.barrel_span_length_um;
            et.span_source = thickness_source_name(spec.span_source);

            // Determine nearest contacted plane layer for pad-to-plane axial thermal resistance.
            int nearest_plane_layer = (pad_layer == eff_span.from) ? eff_span.to : eff_span.from;
            int best_layer_dist = nl + 1;
            for (int li : contacted_layers) {
                const int d = std::abs(li - pad_layer);
                if (d > 0 && d < best_layer_dist) {
                    best_layer_dist = d;
                    nearest_plane_layer = li;
                }
            }
            const std::string& nearest_plane_name = board.layers[static_cast<std::size_t>(nearest_plane_layer)].name;
            et.thermal_span_layers = entry.pad_layer_name + "->" + nearest_plane_name;
            if (const auto exact_th_span = resolve_via_barrel_span_um(eff_stackup, entry.pad_layer_name, nearest_plane_name)) {
                et.thermal_span_length_um = *exact_th_span;
            } else {
                const double frac = (eff_span.to > eff_span.from)
                                        ? static_cast<double>(std::abs(nearest_plane_layer - pad_layer)) /
                                              static_cast<double>(eff_span.to - eff_span.from)
                                        : 1.0;
                et.thermal_span_length_um = std::max(1.0, spec.barrel_span_length_um * frac);
            }

            if (amp.resolved) {
                et.resolved = true;
                et.barrel_area_mm2 = amp.barrel_area_mm2;
                et.single_via_ampacity_a = amp.ampacity_a;
                et.single_via_dc_resistance_ohm = amp.barrel_resistance_ohm;
                et.array_ampacity_ideal_a = static_cast<double>(entry.placed_vias) * amp.ampacity_a;
                if (entry.placed_vias == 0) {
                    et.array_ampacity_a = 0.0;
                    et.array_dc_resistance_ohm = 0.0;
                } else if (entry.placed_vias == 1) {
                    et.array_ampacity_a = amp.ampacity_a;
                    et.array_dc_resistance_ohm = amp.barrel_resistance_ohm;
                } else {
                    et.array_ampacity_a = static_cast<double>(entry.placed_vias) * amp.ampacity_a *
                                          ep.parallel_sharing_factor;
                    et.array_dc_resistance_ohm = amp.barrel_resistance_ohm / static_cast<double>(entry.placed_vias);
                }

                // 1D axial copper-barrel thermal resistance: R_th = L / (k_cu * A_barrel) [K/W].
                // Note: (um * 1e-6) / (W/(m*K) * mm^2 * 1e-6) = um / (k_cu * mm^2).
                if (amp.barrel_area_mm2 > 0.0) {
                    et.single_via_thermal_resistance_c_per_w =
                        et.thermal_span_length_um / (kCopperThermalConductivityWMK * amp.barrel_area_mm2);
                    if (entry.placed_vias > 0) {
                        et.array_thermal_resistance_c_per_w =
                            et.single_via_thermal_resistance_c_per_w / static_cast<double>(entry.placed_vias);
                    }
                }

                if (ep.target_current_a > 0.0) {
                    const ViaCountResult vc = required_via_count(ep.target_current_a, spec, scfg,
                                                                 ep.parallel_sharing_factor);
                    if (vc.resolved) {
                        et.required_vias = vc.required_vias;
                        et.current_adequacy = (entry.placed_vias >= vc.required_vias) ? "pass" : "insufficient";
                    } else {
                        et.current_adequacy = "unresolved";
                        et.unresolved_reason = vc.unresolved_reason;
                    }
                } else {
                    et.current_adequacy = "not_specified";
                }
            } else {
                et.resolved = false;
                et.current_adequacy = "unresolved";
                et.unresolved_reason = amp.unresolved_reason;
            }
        }

        // Mandatory manufacturing disclosure (never omitted).
        entry.disclosure = build_disclosure(pad, entry.placed_vias, via_drill, ep.vippo_mode,
                                            ep.copper_filled_vippo);
        if (entry.placed_vias > 0) {
            ++rep.pads_with_arrays;
            rep.total_vias_placed += entry.placed_vias;
            if (ep.vippo_mode == VippoMode::FilledAndCappedVippo) ++rep.vippo_arrays;
            else ++rep.open_hole_arrays;
            rep.manufacturing_disclosures.push_back(entry.disclosure.summary);
        }

        rep.arrays.push_back(std::move(entry));
    }

    if (rep.manufacturing_disclosures.empty()) {
        rep.manufacturing_disclosures.push_back(
            "DISCLOSURE: Pad via-array synthesis enabled (vippo_mode=" +
            std::string(vippo_mode_name(cfg.vippo_mode)) + "); 0 pad vias placed.");
    }
    return output;
}

std::string format_pad_via_array_json(const PadViaArrayReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{"
      << "\"enabled\":" << (report.enabled ? "true" : "false")
      << ",\"disclosure_emitted\":" << (report.disclosure_emitted ? "true" : "false")
      << ",\"pads_evaluated\":" << report.pads_evaluated
      << ",\"pads_eligible\":" << report.pads_eligible
      << ",\"pads_with_arrays\":" << report.pads_with_arrays
      << ",\"total_vias_placed\":" << report.total_vias_placed
      << ",\"open_hole_arrays\":" << report.open_hole_arrays
      << ",\"vippo_arrays\":" << report.vippo_arrays
      << ",\"manufacturing_disclosures\":[";
    for (std::size_t i = 0; i < report.manufacturing_disclosures.size(); ++i) {
        if (i) o << ',';
        o << json_text(report.manufacturing_disclosures[i]);
    }
    o << "],\"refusals\":[";
    for (std::size_t i = 0; i < report.refusals.size(); ++i) {
        if (i) o << ',';
        o << json_text(report.refusals[i]);
    }
    o << "],\"notes\":[";
    for (std::size_t i = 0; i < report.notes.size(); ++i) {
        if (i) o << ',';
        o << json_text(report.notes[i]);
    }
    o << "],\"arrays\":[";
    for (std::size_t i = 0; i < report.arrays.size(); ++i) {
        if (i) o << ',';
        o << pad_via_entry_json(report.arrays[i]);
    }
    o << "]}";
    return o.str();
}

}  // namespace kr
