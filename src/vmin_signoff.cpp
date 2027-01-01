// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/vmin_signoff.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace kr {

namespace {

constexpr double kUmToM = 1e-6;
constexpr double kConnectTolUm = 5.0;

bool is_finite_pos(double v) { return std::isfinite(v) && v > 0.0; }
bool is_finite_nonneg(double v) { return std::isfinite(v) && v >= 0.0; }

std::string pad_key(std::string_view ref, std::string_view pin) {
    return std::string(ref) + "-" + std::string(pin);
}

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20u) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int sig = 9) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(sig) << v;
    std::string s = o.str();
    if (s == "-0") s = "0";
    return s;
}

std::string json_opt_num(const std::optional<double>& v, int sig = 9) {
    return v ? json_num(*v, sig) : "null";
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        if (ch == '&') out += "&amp;";
        else if (ch == '<') out += "&lt;";
        else if (ch == '>') out += "&gt;";
        else if (ch == '"') out += "&quot;";
        else out += ch;
    }
    return out;
}

bool point_in_copper_pour(Vec2 p, const CopperPour& pour, double tol = kZeroGap) {
    if (pour.outline_um.size() < 3) return false;
    if (!point_in_polygon(p, pour.outline_um) &&
        dist_point_polyline_closed(p, pour.outline_um) > tol) {
        return false;
    }
    for (const auto& hole : pour.holes_um) {
        if (hole.size() >= 3 && point_in_polygon(p, hole) &&
            dist_point_polyline_closed(p, hole) > tol) {
            return false;
        }
    }
    return true;
}

std::pair<int, int> pad_layer_range(const CopperPad& pad, int num_layers) {
    if (pad.top_layer >= 0 && pad.bot_layer >= pad.top_layer) {
        return {std::clamp(pad.top_layer, 0, num_layers - 1),
                std::clamp(pad.bot_layer, 0, num_layers - 1)};
    }
    const int l = std::clamp(pad.layer, 0, num_layers - 1);
    return {l, l};
}

std::pair<int, int> via_layer_range(const CopperVia& via, int num_layers) {
    const int lo = std::clamp(std::min(via.top_layer, via.bot_layer), 0, num_layers - 1);
    const int hi = std::clamp(std::max(via.top_layer, via.bot_layer), 0, num_layers - 1);
    return {lo, hi};
}

bool ranges_overlap(std::pair<int, int> a, std::pair<int, int> b) {
    return std::max(a.first, b.first) <= std::min(a.second, b.second);
}

Box pour_bbox(const CopperPour& pour) {
    Box b;
    for (const auto& p : pour.outline_um) b.add(p);
    return b;
}

bool box_overlaps(const Box& a, const Box& b) {
    return !(a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0);
}

bool segment_touches_pour(Vec2 a, Vec2 b, double half_w, const CopperPour& pour) {
    if (pour.outline_um.size() < 3) return false;
    const double tol = half_w + kConnectTolUm;
    const Box pbb = pour_bbox(pour).inflated(tol);
    Box sbb;
    sbb.add(a);
    sbb.add(b);
    if (!box_overlaps(pbb, sbb)) return false;
    if (point_in_copper_pour(a, pour, tol) || point_in_copper_pour(b, pour, tol) ||
        point_in_copper_pour((a + b) * 0.5, pour, tol)) {
        return true;
    }
    const std::size_t n = pour.outline_um.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p0 = pour.outline_um[i];
        const Vec2 p1 = pour.outline_um[(i + 1) % n];
        if (dist_segment_segment(a, b, p0, p1) <= tol) return true;
    }
    return false;
}

bool pours_touch_same_layer(const CopperPour& a, const CopperPour& b) {
    if (a.layer != b.layer || a.outline_um.size() < 3 || b.outline_um.size() < 3) return false;
    if (!box_overlaps(pour_bbox(a).inflated(kConnectTolUm), pour_bbox(b))) return false;
    for (const auto& p : a.outline_um) {
        if (point_in_copper_pour(p, b, kConnectTolUm)) return true;
    }
    for (const auto& p : b.outline_um) {
        if (point_in_copper_pour(p, a, kConnectTolUm)) return true;
    }
    return false;
}

bool pad_touches_pour(const CopperPad& pad, const CopperPour& pour, int num_layers) {
    const auto pr = pad_layer_range(pad, num_layers);
    if (pour.layer < pr.first || pour.layer > pr.second) return false;
    const Box pbb = pad.shape_um.bbox().empty()
                        ? Box{pad.center_um.x, pad.center_um.y, pad.center_um.x, pad.center_um.y}
                        : pad.shape_um.bbox();
    if (!box_overlaps(pour_bbox(pour).inflated(kConnectTolUm), pbb)) return false;
    return point_in_copper_pour(pad.center_um, pour, kConnectTolUm) ||
           point_in_copper_pour({pbb.x0, pbb.y0}, pour, kConnectTolUm) ||
           point_in_copper_pour({pbb.x1, pbb.y1}, pour, kConnectTolUm);
}

bool pad_touches_track(const CopperPad& pad, const CopperTrack& tr, int num_layers) {
    const auto pr = pad_layer_range(pad, num_layers);
    if (tr.layer < pr.first || tr.layer > pr.second) return false;
    const double tol = 0.5 * tr.width_um + kConnectTolUm;
    const Box pbb = pad.shape_um.bbox().empty()
                        ? Box{pad.center_um.x, pad.center_um.y, pad.center_um.x, pad.center_um.y}
                        : pad.shape_um.bbox();
    Box tbb;
    tbb.add(tr.start_um);
    tbb.add(tr.end_um);
    if (!box_overlaps(pbb.inflated(tol), tbb)) return false;
    if (dist_point_segment(pad.center_um, tr.start_um, tr.end_um) <=
        tol + 0.5 * std::max(pbb.x1 - pbb.x0, pbb.y1 - pbb.y0)) {
        // Sample endpoints and closest point on segment to pad center.
        const Vec2 ab = tr.end_um - tr.start_um;
        const double len2 = dot(ab, ab);
        const double t = len2 > 0.0 ? std::clamp(dot(pad.center_um - tr.start_um, ab) / len2, 0.0, 1.0) : 0.0;
        const Vec2 closest = tr.start_um + ab * t;
        if (dist_point_shape(closest, pad.shape_um) <= tol ||
            dist_point_shape(tr.start_um, pad.shape_um) <= tol ||
            dist_point_shape(tr.end_um, pad.shape_um) <= tol) {
            return true;
        }
    }
    return false;
}

struct Dsu {
    std::vector<int> parent;
    explicit Dsu(std::size_t n) : parent(n) {
        std::iota(parent.begin(), parent.end(), 0);
    }
    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    }
    void unite(int a, int b) {
        const int ra = find(a);
        const int rb = find(b);
        if (ra != rb) {
            if (ra < rb) parent[static_cast<std::size_t>(rb)] = ra;
            else parent[static_cast<std::size_t>(ra)] = rb;
        }
    }
};

std::optional<double> sample_active_voltage(
    const DcNetSolveResult& dc,
    int layer,
    Vec2 pos_um) {
    const auto& g = dc.assumptions;
    if (layer < 0 || layer >= g.num_layers || g.nx <= 0 || g.ny <= 0 ||
        !(g.dx_um > 0.0) || !(g.dy_um > 0.0)) {
        return std::nullopt;
    }
    const int cx = std::clamp(static_cast<int>(std::floor((pos_um.x - g.domain_um.x0) / g.dx_um)),
                              0, g.nx - 1);
    const int cy = std::clamp(static_cast<int>(std::floor((pos_um.y - g.domain_um.y0) / g.dy_um)),
                              0, g.ny - 1);
    const std::size_t cidx =
        (static_cast<std::size_t>(layer) * static_cast<std::size_t>(g.ny) +
         static_cast<std::size_t>(cy)) *
            static_cast<std::size_t>(g.nx) +
        static_cast<std::size_t>(cx);
    if (cidx < dc.cell_active.size() && dc.cell_active[cidx] != 0u) {
        return dc.cell_voltage_v[cidx];
    }
    return std::nullopt;
}

struct TrackFlowMeasurement {
    double current_a = 0.0;
    double voltage_drop_mv = 0.0;
    double linear_density_a_mm = 0.0;
};

TrackFlowMeasurement measure_track_flow(
    const ThermalDcBoard& board,
    const DcNetSolveResult& dc,
    const std::vector<double>* cell_temp_c,
    const std::vector<const CopperPour*>& net_pours,
    const CopperTrack& tr,
    bool inside_pour) {
    TrackFlowMeasurement out;
    const Vec2 delta = tr.end_um - tr.start_um;
    const double len_um = norm(delta);
    if (!(len_um > 1e-6) || !(tr.width_um > 0.0)) return out;

    const auto& g = dc.assumptions;
    const Vec2 dir = delta * (1.0 / len_um);
    const Vec2 perp{-dir.y, dir.x};
    const Vec2 mid = (tr.start_um + tr.end_um) * 0.5;

    const auto v0 = sample_active_voltage(dc, tr.layer, tr.start_um);
    const auto v1 = sample_active_voltage(dc, tr.layer, tr.end_um);
    if (v0 && v1) {
        out.voltage_drop_mv = std::abs(*v0 - *v1) * 1000.0;
    }

    const double step_um = std::max(g.dx_um, g.dy_um);
    const double cell_area_mm2 = (g.dx_um * 1e-3) * (g.dy_um * 1e-3);
    const double t_m = board.stackup.layer_thickness_um[static_cast<std::size_t>(tr.layer)] * kUmToM;
    const double aspect_x = g.dy_um / g.dx_um;
    const double aspect_y = g.dx_um / g.dy_um;

    auto cell_idx = [&](int ix, int iy) -> std::size_t {
        return (static_cast<std::size_t>(tr.layer) * static_cast<std::size_t>(g.ny) +
                static_cast<std::size_t>(iy)) *
                   static_cast<std::size_t>(g.nx) +
               static_cast<std::size_t>(ix);
    };
    auto cell_pos = [&](int ix, int iy) -> Vec2 {
        return {
            g.domain_um.x0 + (static_cast<double>(ix) + 0.5) * g.dx_um,
            g.domain_um.y0 + (static_cast<double>(iy) + 0.5) * g.dy_um};
    };
    auto cell_fill = [&](std::size_t idx) -> double {
        if (idx < dc.cell_copper_mm2.size() && cell_area_mm2 > 0.0) {
            return std::clamp(dc.cell_copper_mm2[idx] / cell_area_mm2, 0.0, 1.0);
        }
        return dc.cell_active[idx] != 0u ? 1.0 : 0.0;
    };
    auto cell_sigma = [&](std::size_t idx) -> double {
        const double tc = (cell_temp_c != nullptr && idx < cell_temp_c->size())
                              ? (*cell_temp_c)[idx]
                              : board.materials.ambient_c;
        return board.materials.copper_sigma_at(tc);
    };

    // Discrete Kirchhoff cut across the track midpoint perpendicular to `dir`.
    const double half_perp = 0.5 * tr.width_um + 1.0 * step_um;
    const double half_para = std::min(0.45 * len_um, 1.5 * step_um);
    bool cut_used = false;
    if (!inside_pour && len_um >= 1.5 * step_um && half_para > 0.0) {
        const double rad = half_perp + half_para + step_um;
        const int ix0 = std::clamp(
            static_cast<int>(std::floor((mid.x - rad - g.domain_um.x0) / g.dx_um)), 0, g.nx - 1);
        const int ix1 = std::clamp(
            static_cast<int>(std::floor((mid.x + rad - g.domain_um.x0) / g.dx_um)), 0, g.nx - 1);
        const int iy0 = std::clamp(
            static_cast<int>(std::floor((mid.y - rad - g.domain_um.y0) / g.dy_um)), 0, g.ny - 1);
        const int iy1 = std::clamp(
            static_cast<int>(std::floor((mid.y + rad - g.domain_um.y0) / g.dy_um)), 0, g.ny - 1);

        auto in_corridor = [&](int ix, int iy) -> bool {
            const std::size_t idx = cell_idx(ix, iy);
            if (dc.cell_active[idx] == 0u) return false;
            const Vec2 p = cell_pos(ix, iy);
            const Vec2 rel = p - mid;
            if (std::abs(dot(rel, perp)) > half_perp) return false;
            if (std::abs(dot(rel, dir)) > half_para + step_um) return false;
            for (const CopperPour* pour : net_pours) {
                if (pour->layer == tr.layer && point_in_copper_pour(p, *pour, 0.0)) {
                    return false;
                }
            }
            return true;
        };

        double flux_a = 0.0;
        int cut_edges = 0;
        auto consider_edge = [&](int ax, int ay, int bx, int by, double aspect) {
            if (!in_corridor(ax, ay) || !in_corridor(bx, by)) return;
            const double sa = dot(cell_pos(ax, ay) - mid, dir);
            const double sb = dot(cell_pos(bx, by) - mid, dir);
            if ((sa < 0.0 && sb >= 0.0) || (sb < 0.0 && sa >= 0.0)) {
                const std::size_t ga = cell_idx(ax, ay);
                const std::size_t gb = cell_idx(bx, by);
                const double gsa = cell_fill(ga) * cell_sigma(ga) * t_m;
                const double gsb = cell_fill(gb) * cell_sigma(gb) * t_m;
                if (!(gsa > 0.0) || !(gsb > 0.0)) return;
                const double g_edge = aspect * (2.0 * gsa * gsb) / (gsa + gsb);
                const double dv = (sa < 0.0) ? (dc.cell_voltage_v[ga] - dc.cell_voltage_v[gb])
                                             : (dc.cell_voltage_v[gb] - dc.cell_voltage_v[ga]);
                flux_a += g_edge * dv;
                ++cut_edges;
            }
        };

        for (int iy = iy0; iy <= iy1; ++iy) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                if (ix + 1 <= ix1) consider_edge(ix, iy, ix + 1, iy, aspect_x);
                if (iy + 1 <= iy1) consider_edge(ix, iy, ix, iy + 1, aspect_y);
            }
        }
        if (cut_edges > 0) {
            out.current_a = std::abs(flux_a);
            cut_used = true;
        }
    }

    if (!cut_used && out.voltage_drop_mv > 0.0) {
        const double sigma = board.materials.copper_sigma_at(board.materials.ambient_c);
        const double w_m = tr.width_um * kUmToM;
        const double l_m = len_um * kUmToM;
        out.current_a = (out.voltage_drop_mv * 1e-3) * sigma * w_m * t_m / l_m;
    }

    out.linear_density_a_mm = out.current_a / (tr.width_um * 1e-3);
    return out;
}

double compute_trace_ampacity_safe(
    double width_um,
    double thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg) {
    const auto r = ampacity_a(width_um, thickness_um, is_outer, cfg);
    if (r.resolved) return r.current_a;
    // Handle conductors wider than IPC-2152 Universal Chart's 2000 mil^2 upper bound cleanly.
    CurrentSizingConfig wide_cfg = cfg;
    wide_cfg.valid_range.max_area_mil2 = 1e6;
    wide_cfg.valid_range.max_current_a = 1e4;
    wide_cfg.valid_range.max_width_um = 1e6;
    wide_cfg.valid_range.min_area_mil2 = 0.01;
    wide_cfg.valid_range.min_current_a = 1e-4;
    const auto rw = ampacity_a(width_um, thickness_um, is_outer, wide_cfg);
    return rw.resolved ? rw.current_a : 0.0;
}

// Every verdict except a pass is a finding. An unknown voltage is not safe.
void add_pin_voltage_findings(VminCaseSignoffResult& res) {
    for (const auto& check : res.pin_voltage_checks) {
        VminSignoffFinding f;
        f.severity = "warning";
        switch (check.verdict) {
            case PinVoltageVerdict::Pass:
                continue;
            case PinVoltageVerdict::PossibleExcess:
                f.code = "pin_voltage.possible_excess";
                break;
            case PinVoltageVerdict::DefiniteExcess:
                f.code = "pin_voltage.definite_excess";
                f.severity = "error";
                break;
            case PinVoltageVerdict::Unassessed:
                f.code = "pin_voltage.unassessed";
                break;
        }
        f.element = pad_key(check.spec.input.ref, check.spec.input.pin);
        f.message = pin_voltage_message(check);
        res.findings.push_back(std::move(f));
    }
}

}  // namespace

const char* branch_kind_name(BranchKind kind) {
    switch (kind) {
        case BranchKind::Power: return "power";
        case BranchKind::Sense: return "sense";
    }
    return "power";
}

const char* vmin_source_name(VminSource source) {
    switch (source) {
        case VminSource::None: return "none";
        case VminSource::Terminal: return "terminal";
        case VminSource::Device: return "device";
        case VminSource::Case: return "case";
        case VminSource::PartCache: return "part_cache";
    }
    return "none";
}

const char* neck_kind_name(NeckKind kind) {
    switch (kind) {
        case NeckKind::SplitPourBridge: return "split_pour_bridge";
        case NeckKind::SeriesTrackNeck: return "series_track_neck";
        case NeckKind::PourConstriction: return "pour_constriction";
    }
    return "series_track_neck";
}

const char* vmin_finding_code_name(VminFindingCode code) {
    switch (code) {
        case VminFindingCode::KelvinSenseResistance: return "vmin.kelvin_sense_resistance";
        case VminFindingCode::PinUndervoltage: return "vmin.pin_undervoltage";
        case VminFindingCode::PowerTrackAmpacity: return "vmin.power_track_ampacity";
        case VminFindingCode::SeriesPourNeck: return "vmin.series_pour_neck";
        case VminFindingCode::ViaClusterAmpacity: return "vmin.via_cluster_ampacity";
    }
    return "vmin.kelvin_sense_resistance";
}

std::map<std::string, double> resolve_part_vmin_map(
    const KiCadPcb& pcb,
    const PartDataCache& cache) {
    std::map<std::string, double> out;
    if (cache.empty()) return out;
    const auto queries = extract_board_part_queries(pcb);
    for (const auto& q : queries) {
        const PartThermalElectricalRecord* rec = cache.peek(q);
        if (rec == nullptr || rec->not_found || !rec->v_in_min_v.has_value()) continue;
        const double vmin = *rec->v_in_min_v.value;
        if (!is_finite_pos(vmin)) continue;
        for (const auto& ref : q.references) {
            if (!ref.empty()) out.emplace(ref, vmin);
        }
    }
    return out;
}

VminCaseSignoffResult evaluate_vmin_signoff_case(
    const ThermalDcBoard& board,
    const VminCaseSpec& spec,
    const std::map<std::string, double>* part_vmin_by_ref,
    const ThermalDcReport* precomputed_supply_report) {
    VminCaseSignoffResult res;
    res.name = spec.name;
    res.net = spec.net;
    res.disclaimer = kThermalDcDisclaimer;

    // 1. Validate inputs.
    if (spec.net.empty() || spec.reference.ref.empty() || spec.reference.pin.empty()) {
        res.error = "missing net or reference pad";
        return res;
    }
    if (spec.terminals.empty()) {
        res.error = "no terminals specified";
        return res;
    }
    if (!is_finite_pos(spec.grid_pitch_um)) {
        res.error = "grid_pitch_um must be finite and positive";
        return res;
    }
    if (!is_finite_nonneg(spec.sense_current_threshold_a)) {
        res.error = "sense_current_threshold_a must be finite and non-negative";
        return res;
    }
    if (!is_finite_pos(spec.via_cluster_pitch_um) || !is_finite_pos(spec.delta_t_c) ||
        !is_finite_pos(spec.parallel_via_sharing_factor) || spec.parallel_via_sharing_factor > 1.0) {
        res.error = "invalid via clustering or ampacity parameters";
        return res;
    }
    if (spec.via_wall_um && !is_finite_pos(*spec.via_wall_um)) {
        res.error = "via_wall_um must be finite and positive";
        return res;
    }
    if (spec.ambient_c && (!std::isfinite(*spec.ambient_c) || *spec.ambient_c < -55.0 || *spec.ambient_c > 200.0)) {
        res.error = "ambient_c must be finite and in [-55, 200] C";
        return res;
    }
    if (spec.v_source_nom_v && !is_finite_pos(*spec.v_source_nom_v)) {
        res.error = "v_source_nom must be finite and positive";
        return res;
    }
    if (spec.v_source_min_v && !is_finite_pos(*spec.v_source_min_v)) {
        res.error = "v_source_min must be finite and positive";
        return res;
    }
    if (spec.include_return_drop && spec.return_net.empty()) {
        res.error = "include_return_drop requires return_net";
        return res;
    }

    try {
        res.pin_voltage_checks = check_pin_voltages(board, spec.pin_voltage_checks);
    } catch (const std::invalid_argument& e) {
        res.error = e.what();
        return res;
    }

    res.v_source_nom_v = spec.v_source_nom_v;
    res.v_source_min_v = spec.v_source_min_v ? spec.v_source_min_v : spec.v_source_nom_v;

    // 2. Prepare working board copy with configured via wall and temperature.
    ThermalDcBoard work = board;
    if (spec.via_wall_um) work.materials.via_plating_um = *spec.via_wall_um;
    if (spec.ambient_c) work.materials.ambient_c = *spec.ambient_c;

    // Resolve reference and terminals (supporting multi-pad terminals on one net).
    auto collect_part_pins_on_net = [&](const std::string& net_name,
                                        const std::string& ref) -> std::vector<std::string> {
        std::set<std::string> fitted_pins;
        std::set<std::string> unfitted_pins;
        for (const auto& p : work.pads) {
            if (p.net != net_name || p.ref != ref) continue;
            if (p.fitted) fitted_pins.insert(p.pin);
            else unfitted_pins.insert(p.pin);
        }
        const auto& chosen = !fitted_pins.empty() ? fitted_pins : unfitted_pins;
        return std::vector<std::string>(chosen.begin(), chosen.end());
    };

    const auto ref_resolved =
        resolve_dc_terminal_pads(work, spec.net, spec.reference.ref, spec.reference.pin);
    if (!ref_resolved.ok) {
        res.error = "reference: " + ref_resolved.error;
        return res;
    }
    const std::vector<std::size_t>& ref_pad_indices = ref_resolved.pad_indices;

    std::set<std::pair<std::string, std::string>> seen_pads;
    seen_pads.emplace(spec.reference.ref, spec.reference.pin);
    std::vector<std::vector<std::size_t>> term_pad_indices;
    term_pad_indices.reserve(spec.terminals.size());
    std::vector<BranchKind> term_branch;
    term_branch.reserve(spec.terminals.size());

    work.pad_currents.clear();
    double balance_a = 0.0;
    double total_load_a = 0.0;
    for (const auto& t : spec.terminals) {
        if (!std::isfinite(t.current_a)) {
            res.error = "non-finite current for " + pad_key(t.ref, t.pin);
            return res;
        }
        if (t.v_min_v && !is_finite_pos(*t.v_min_v)) {
            res.error = "v_min must be finite and positive for " + pad_key(t.ref, t.pin);
            return res;
        }
        if (t.max_sense_mohm && !is_finite_nonneg(*t.max_sense_mohm)) {
            res.error = "max_sense_mohm must be finite and non-negative for " + pad_key(t.ref, t.pin);
            return res;
        }
        if (!seen_pads.emplace(t.ref, t.pin).second) {
            res.error = "duplicate pad " + pad_key(t.ref, t.pin);
            return res;
        }
        const auto term_resolved = resolve_dc_terminal_pads(work, spec.net, t.ref, t.pin);
        if (!term_resolved.ok) {
            res.error = term_resolved.error;
            return res;
        }
        term_pad_indices.push_back(term_resolved.pad_indices);
        const bool is_sense = t.is_sense || std::abs(t.current_a) <= spec.sense_current_threshold_a;
        term_branch.push_back(is_sense ? BranchKind::Sense : BranchKind::Power);
        if (!is_sense && t.current_a < 0.0) {
            total_load_a += -t.current_a;
        }
        balance_a -= t.current_a;
        work.pad_currents.push_back({spec.net, t.ref, t.pin, t.current_a, std::nullopt});
    }
    work.pad_currents.push_back({spec.net, spec.reference.ref, spec.reference.pin, balance_a, 0.0});
    res.total_load_current_a = total_load_a;

    // A cached solution can have different jumper ratings or connections.
    if (!work.jumpers.empty()) {
        precomputed_supply_report = nullptr;
    } else if (precomputed_supply_report && !precomputed_supply_report->dc_results.empty() &&
               !precomputed_supply_report->dc_results.front().jumpers.empty()) {
        res.error = "The board lacks the jumper data in the supply report.";
        return res;
    }

    // Apply optional part power overrides when solving standalone coupled thermal.
    if (precomputed_supply_report == nullptr && !spec.power_w.empty()) {
        for (const auto& [ref, w] : spec.power_w) {
            if (!is_finite_nonneg(w)) {
                res.error = "invalid power_w for " + ref;
                return res;
            }
            const auto it_load = work.load_inputs.find(ref);
            if (it_load != work.load_inputs.end() && it_load->second.footprint.dnp) continue;
            bool found = false;
            for (auto& hs : work.heat_sources) {
                if (hs.ref == ref) {
                    hs.power_w = w;
                    found = true;
                    break;
                }
            }
            if (!found) {
                PartHeatSource hs;
                hs.ref = ref;
                hs.power_w = w;
                for (const auto& p : work.pads) {
                    if (p.ref != ref) continue;
                    if (hs.footprint_um.empty()) hs.layer = p.layer;
                    hs.footprint_um.add(p.shape_um.bbox());
                }
                if (!hs.footprint_um.empty()) work.heat_sources.push_back(std::move(hs));
            }
        }
    }

    // 3. Solve supply net (reuse precomputed coupled report if provided).
    ThermalDcOptions dc_opt;
    dc_opt.cell_size_um = spec.grid_pitch_um;
    dc_opt.compute_bottlenecks = false;
    dc_opt.named_dc_case = true;
    dc_opt.audit_pth = spec.audit_pth || spec.strict_via_current;

    ThermalDcReport local_report;
    DcNetSolveResult local_dc;
    const DcNetSolveResult* supply_dc = nullptr;
    const std::vector<double>* supply_temp_grid = nullptr;
    double max_solved_temp_c = work.materials.ambient_c;

    if (precomputed_supply_report != nullptr) {
        if (!precomputed_supply_report->ok || precomputed_supply_report->dc_results.empty()) {
            res.error = "precomputed supply report is invalid";
            return res;
        }
        supply_dc = &precomputed_supply_report->dc_results.front();
        if (dc_opt.audit_pth && !supply_dc->pth_audited) {
            res.error = "The supply result does not include a PTH audit.";
            return res;
        }
        if (!precomputed_supply_report->thermal_result.cell_temp_c.empty()) {
            supply_temp_grid = &precomputed_supply_report->thermal_result.cell_temp_c;
            max_solved_temp_c = precomputed_supply_report->max_temp_c;
        }
    } else if (spec.coupled_thermal) {
        local_report = solve_coupled_thermal_dc(work, dc_opt);
        if (!local_report.ok || !local_report.converged || local_report.dc_results.empty()) {
            res.error = local_report.error.empty() ? "coupled DC solve failed" : local_report.error;
            return res;
        }
        supply_dc = &local_report.dc_results.front();
        supply_temp_grid = &local_report.thermal_result.cell_temp_c;
        max_solved_temp_c = local_report.max_temp_c;
    } else {
        local_dc = solve_dc_net(work, spec.net, dc_opt, nullptr);
        if (!local_dc.ok) {
            res.error = local_dc.error.empty() ? "DC solve failed" : local_dc.error;
            return res;
        }
        supply_dc = &local_dc;
    }

    res.jumpers = supply_dc->jumpers;

    // Populate assumptions for JSON/HTML reporting (Decision 39).
    const auto& ga = supply_dc->assumptions;
    res.assumptions.disclaimer = kThermalDcDisclaimer;
    res.assumptions.ambient_c = ga.ambient_c;
    res.assumptions.max_solved_temp_c = max_solved_temp_c;
    res.assumptions.via_wall_um = ga.via_plating_um;
    res.assumptions.grid_pitch_um = ga.cell_size_um;
    res.assumptions.dx_um = ga.dx_um;
    res.assumptions.dy_um = ga.dy_um;
    res.assumptions.delta_t_c = spec.delta_t_c;
    res.assumptions.sense_current_threshold_a = spec.sense_current_threshold_a;
    res.assumptions.via_cluster_pitch_um = spec.via_cluster_pitch_um;
    res.assumptions.include_return_drop = spec.include_return_drop;
    res.assumptions.return_net = spec.return_net;
    res.assumptions.coupled_thermal = spec.coupled_thermal;
    res.assumptions.layer_names = ga.layer_names;
    res.assumptions.layer_thickness_um = ga.layer_thickness_um;
    res.assumptions.layer_thickness_source.clear();
    for (int l = 0; l < ga.num_layers; ++l) {
        const auto src = (static_cast<std::size_t>(l) < work.stackup.layer_thickness_source.size())
                             ? work.stackup.layer_thickness_source[static_cast<std::size_t>(l)]
                             : ThicknessSource::DefaultFallback;
        res.assumptions.layer_thickness_source.emplace_back(thickness_source_name(src));
    }

    res.via_currents.push_back(check_via_currents(work.stackup, *supply_dc, spec.delta_t_c));

    // Map solved supply pad results by (ref, pin).
    bool any_multi_pad = !supply_dc->assumptions.multi_pad_terminal_assumption.empty();
    std::map<std::pair<std::string, std::string>, const DcPadResult*> supply_pad_res;
    for (const auto& pr : supply_dc->pads) {
        supply_pad_res[{pr.ref, pr.pin}] = &pr;
    }
    const DcPadResult* supply_ref_pad = supply_pad_res.at({spec.reference.ref, spec.reference.pin});
    const double supply_ref_v = supply_ref_pad->voltage_v;
    if (supply_ref_pad->pad_count > 1) {
        res.reference_terminal = *supply_ref_pad;
        any_multi_pad = true;
    }

    // 4. Optional ground/return network solve.
    std::map<std::pair<std::string, std::string>, double> return_pad_v;
    std::map<std::string, std::vector<std::string>> return_pins_by_ref;
    double return_ref_v = 0.0;

    if (spec.include_return_drop) {
        ThermalDcBoard ret_board = work;
        ret_board.pad_currents.clear();

        PadRef ret_ref;
        if (spec.return_reference) {
            ret_ref = *spec.return_reference;
            const auto rr = resolve_dc_terminal_pads(work, spec.return_net, ret_ref.ref, ret_ref.pin);
            if (!rr.ok) {
                res.error = "return_reference: " + rr.error;
                return res;
            }
        } else {
            const auto src_ret_pins = collect_part_pins_on_net(spec.return_net, spec.reference.ref);
            if (src_ret_pins.size() != 1) {
                res.error = "cannot infer unique return_reference pad for " + spec.reference.ref +
                            " on " + spec.return_net;
                return res;
            }
            const auto rr =
                resolve_dc_terminal_pads(work, spec.return_net, spec.reference.ref, src_ret_pins.front());
            if (!rr.ok) {
                res.error = "return_reference: " + rr.error;
                return res;
            }
            ret_ref = {spec.reference.ref, src_ret_pins.front()};
        }

        // Accumulate return currents per return terminal (positive enters ground copper).
        std::map<std::pair<std::string, std::string>, double> ret_injected;
        if (!spec.return_terminals.empty()) {
            for (const auto& rt : spec.return_terminals) {
                if (!std::isfinite(rt.current_a)) {
                    res.error = "non-finite return current for " + pad_key(rt.ref, rt.pin);
                    return res;
                }
                const auto rr = resolve_dc_terminal_pads(work, spec.return_net, rt.ref, rt.pin);
                if (!rr.ok) {
                    res.error = "return terminal: " + rr.error;
                    return res;
                }
                ret_injected[{rt.ref, rt.pin}] += rt.current_a;
                return_pins_by_ref[rt.ref].push_back(rt.pin);
            }
        } else {
            for (std::size_t ti = 0; ti < spec.terminals.size(); ++ti) {
                const auto& t = spec.terminals[ti];
                if (term_branch[ti] == BranchKind::Sense || !(t.current_a < 0.0)) continue;
                const double ret_i = -t.current_a;
                if (t.return_pin) {
                    const auto rr =
                        resolve_dc_terminal_pads(work, spec.return_net, t.ref, *t.return_pin);
                    if (!rr.ok) {
                        res.error = "return_pin: " + rr.error;
                        return res;
                    }
                    ret_injected[{t.ref, *t.return_pin}] += ret_i;
                    return_pins_by_ref[t.ref].push_back(*t.return_pin);
                } else {
                    const auto part_ret_pins = collect_part_pins_on_net(spec.return_net, t.ref);
                    if (part_ret_pins.empty()) {
                        res.error = "no return pad found for " + t.ref + " on " + spec.return_net;
                        return res;
                    }
                    for (const auto& rpin : part_ret_pins) {
                        const auto rr = resolve_dc_terminal_pads(work, spec.return_net, t.ref, rpin);
                        if (!rr.ok) {
                            res.error = "return pad: " + rr.error;
                            return res;
                        }
                    }
                    const double share = ret_i / static_cast<double>(part_ret_pins.size());
                    for (const auto& rpin : part_ret_pins) {
                        ret_injected[{t.ref, rpin}] += share;
                        return_pins_by_ref[t.ref].push_back(rpin);
                    }
                }
            }
        }
        for (auto& [ref_name, pins] : return_pins_by_ref) {
            (void)ref_name;
            std::sort(pins.begin(), pins.end());
            pins.erase(std::unique(pins.begin(), pins.end()), pins.end());
        }

        double ret_total = 0.0;
        for (const auto& [rp, amps] : ret_injected) {
            if (rp.first == ret_ref.ref && rp.second == ret_ref.pin) continue;
            ret_total += amps;
            ret_board.pad_currents.push_back({spec.return_net, rp.first, rp.second, amps, std::nullopt});
        }
        ret_board.pad_currents.push_back({spec.return_net, ret_ref.ref, ret_ref.pin, -ret_total, 0.0});

        const auto ret_dc = solve_dc_net(ret_board, spec.return_net, dc_opt, supply_temp_grid);
        if (!ret_dc.ok) {
            res.error = "return net " + spec.return_net + ": " + ret_dc.error;
            return res;
        }
        res.via_currents.push_back(check_via_currents(work.stackup, ret_dc, spec.delta_t_c));
        res.jumpers.insert(res.jumpers.end(), ret_dc.jumpers.begin(), ret_dc.jumpers.end());
        for (const auto& pr : ret_dc.pads) {
            return_pad_v[{pr.ref, pr.pin}] = pr.voltage_v;
            if (pr.pad_count > 1) {
                res.return_terminals.push_back(pr);
                any_multi_pad = true;
            }
        }
        return_ref_v = return_pad_v.at({ret_ref.ref, ret_ref.pin});
    }

    // 5. Build primitive connectivity graph on `spec.net` for power-vs-sense separation
    //    and split-pour bridge detection.
    const int num_layers = work.stackup.num_layers();
    std::vector<const CopperPad*> net_pads;
    std::vector<const CopperPour*> net_pours;
    std::vector<const CopperTrack*> net_tracks;
    std::vector<const CopperVia*> net_vias;
    std::map<std::size_t, std::size_t> board_pad_to_net_pad;

    for (std::size_t i = 0; i < work.pads.size(); ++i) {
        if (work.pads[i].net == spec.net) {
            board_pad_to_net_pad[i] = net_pads.size();
            net_pads.push_back(&work.pads[i]);
        }
    }
    for (const auto& z : work.pours) {
        if (z.net == spec.net) net_pours.push_back(&z);
    }
    for (const auto& tr : work.tracks) {
        if (tr.net == spec.net) net_tracks.push_back(&tr);
    }
    for (const auto& v : work.vias) {
        if (v.net == spec.net) net_vias.push_back(&v);
    }

    const std::size_t nP = net_pads.size();
    const std::size_t nZ = net_pours.size();
    const std::size_t nT = net_tracks.size();
    const std::size_t nV = net_vias.size();
    const std::size_t off_z = nP;
    const std::size_t off_t = nP + nZ;
    const std::size_t off_v = nP + nZ + nT;
    const std::size_t n_nodes = nP + nZ + nT + nV;

    std::vector<std::vector<std::size_t>> adj(n_nodes);
    auto add_edge = [&](std::size_t a, std::size_t b) {
        adj[a].push_back(b);
        adj[b].push_back(a);
    };

    // Keep the power path through each fitted jumper when we prune sense branches.
    for (const auto& row : supply_dc->jumpers) {
        const auto& j = row.part;
        const auto a = resolve_dc_terminal_pads(work, spec.net, j.ref, j.pin_a);
        const auto b = resolve_dc_terminal_pads(work, spec.net, j.ref, j.pin_b);
        add_edge(board_pad_to_net_pad.at(a.pad_indices.front()), board_pad_to_net_pad.at(b.pad_indices.front()));
    }

    // Track <-> Track
    for (std::size_t i = 0; i < nT; ++i) {
        for (std::size_t j = i + 1; j < nT; ++j) {
            if (net_tracks[i]->layer != net_tracks[j]->layer) continue;
            const double tol = 0.5 * (net_tracks[i]->width_um + net_tracks[j]->width_um) + kConnectTolUm;
            if (dist_segment_segment(net_tracks[i]->start_um, net_tracks[i]->end_um,
                                     net_tracks[j]->start_um, net_tracks[j]->end_um) <= tol) {
                add_edge(off_t + i, off_t + j);
            }
        }
    }
    // Pour <-> Pour (same layer)
    Dsu pour_islands(nZ);
    for (std::size_t i = 0; i < nZ; ++i) {
        for (std::size_t j = i + 1; j < nZ; ++j) {
            if (pours_touch_same_layer(*net_pours[i], *net_pours[j])) {
                add_edge(off_z + i, off_z + j);
                pour_islands.unite(static_cast<int>(i), static_cast<int>(j));
            }
        }
    }
    // Track <-> Pour
    std::vector<bool> track_inside_pour(nT, false);
    for (std::size_t ti = 0; ti < nT; ++ti) {
        const auto& tr = *net_tracks[ti];
        const Vec2 mid = (tr.start_um + tr.end_um) * 0.5;
        bool start_in = false;
        bool mid_in = false;
        bool end_in = false;
        for (std::size_t zi = 0; zi < nZ; ++zi) {
            if (net_pours[zi]->layer != tr.layer) continue;
            if (segment_touches_pour(tr.start_um, tr.end_um, 0.5 * tr.width_um, *net_pours[zi])) {
                add_edge(off_t + ti, off_z + zi);
            }
            if (point_in_copper_pour(tr.start_um, *net_pours[zi], 0.0)) start_in = true;
            if (point_in_copper_pour(mid, *net_pours[zi], 0.0)) mid_in = true;
            if (point_in_copper_pour(tr.end_um, *net_pours[zi], 0.0)) end_in = true;
        }
        track_inside_pour[ti] = (start_in && mid_in && end_in);
    }
    // Pad <-> Track & Pad <-> Pour
    for (std::size_t pi = 0; pi < nP; ++pi) {
        for (std::size_t ti = 0; ti < nT; ++ti) {
            if (pad_touches_track(*net_pads[pi], *net_tracks[ti], num_layers)) {
                add_edge(pi, off_t + ti);
            }
        }
        for (std::size_t zi = 0; zi < nZ; ++zi) {
            if (pad_touches_pour(*net_pads[pi], *net_pours[zi], num_layers)) {
                add_edge(pi, off_z + zi);
            }
        }
    }
    // Via <-> Pour / Track / Pad, and track pours touched per via for clustering + pour islands
    std::vector<std::vector<int>> via_pours(nV);
    for (std::size_t vi = 0; vi < nV; ++vi) {
        const auto& v = *net_vias[vi];
        const auto vr = via_layer_range(v, num_layers);
        const double vrad = 0.5 * std::max(v.diameter_um, v.drill_um);
        for (std::size_t zi = 0; zi < nZ; ++zi) {
            const int zl = net_pours[zi]->layer;
            if (zl >= vr.first && zl <= vr.second &&
                point_in_copper_pour(v.pos_um, *net_pours[zi], vrad + kConnectTolUm)) {
                add_edge(off_v + vi, off_z + zi);
                via_pours[vi].push_back(static_cast<int>(zi));
            }
        }
        // Vias stitching two pours join those pours into one multi-layer pour island.
        for (std::size_t k = 1; k < via_pours[vi].size(); ++k) {
            pour_islands.unite(via_pours[vi][0], via_pours[vi][k]);
        }
        for (std::size_t ti = 0; ti < nT; ++ti) {
            const auto& tr = *net_tracks[ti];
            if (tr.layer >= vr.first && tr.layer <= vr.second &&
                dist_point_segment(v.pos_um, tr.start_um, tr.end_um) <=
                    vrad + 0.5 * tr.width_um + kConnectTolUm) {
                add_edge(off_v + vi, off_t + ti);
            }
        }
        for (std::size_t pi = 0; pi < nP; ++pi) {
            const auto pr = pad_layer_range(*net_pads[pi], num_layers);
            if (ranges_overlap(vr, pr) &&
                dist_point_shape(v.pos_um, net_pads[pi]->shape_um) <= vrad + kConnectTolUm) {
                add_edge(off_v + vi, pi);
            }
        }
    }

    // Mark power pads (reference + non-sense terminals) and prune pure sense branches.
    std::vector<bool> is_power_pad(nP, false);
    for (std::size_t idx : ref_pad_indices) {
        is_power_pad[board_pad_to_net_pad.at(idx)] = true;
    }
    for (std::size_t ti = 0; ti < spec.terminals.size(); ++ti) {
        if (term_branch[ti] == BranchKind::Power) {
            for (std::size_t idx : term_pad_indices[ti]) {
                is_power_pad[board_pad_to_net_pad.at(idx)] = true;
            }
        }
    }

    std::vector<bool> in_power_core(n_nodes, true);
    std::vector<int> deg(n_nodes, 0);
    std::vector<std::size_t> prune_q;
    for (std::size_t u = 0; u < n_nodes; ++u) {
        std::sort(adj[u].begin(), adj[u].end());
        adj[u].erase(std::unique(adj[u].begin(), adj[u].end()), adj[u].end());
        deg[u] = static_cast<int>(adj[u].size());
        if (deg[u] <= 1 && !(u < nP && is_power_pad[u])) {
            prune_q.push_back(u);
        }
    }
    for (std::size_t qh = 0; qh < prune_q.size(); ++qh) {
        const std::size_t u = prune_q[qh];
        if (!in_power_core[u]) continue;
        if (u < nP && is_power_pad[u]) continue;
        in_power_core[u] = false;
        for (std::size_t nb : adj[u]) {
            if (!in_power_core[nb]) continue;
            --deg[nb];
            if (deg[nb] <= 1 && !(nb < nP && is_power_pad[nb])) {
                prune_q.push_back(nb);
            }
        }
    }

    // 6. Per-pin V_min sign-off & Kelvin-sense resistance check.
    double max_supply_drop_v = 0.0;
    double max_return_drop_v = 0.0;
    bool have_worst_pin = false;

    for (std::size_t ti = 0; ti < spec.terminals.size(); ++ti) {
        const auto& t = spec.terminals[ti];
        const DcPadResult* solved_pad = supply_pad_res.at({t.ref, t.pin});
        PinVminResult pr;
        pr.ref = t.ref;
        pr.pin = t.pin;
        pr.layer = solved_pad->layer;
        pr.center_um = solved_pad->center_um;
        pr.branch_kind = term_branch[ti];
        pr.current_a = t.current_a;
        pr.pad_count = solved_pad->pad_count;
        pr.pad_shares = solved_pad->pad_shares;
        if (pr.pad_count > 1) any_multi_pad = true;

        const double v_pad_sup = solved_pad->voltage_v;
        pr.dv_supply_v = std::max(0.0, supply_ref_v - v_pad_sup);

        if (spec.include_return_drop && pr.branch_kind == BranchKind::Power) {
            double worst_ret_v = return_ref_v;
            std::string worst_rpin;
            if (t.return_pin) {
                const auto it = return_pad_v.find({t.ref, *t.return_pin});
                if (it != return_pad_v.end()) {
                    worst_ret_v = it->second;
                    worst_rpin = *t.return_pin;
                }
            } else {
                const auto it_list = return_pins_by_ref.find(t.ref);
                if (it_list != return_pins_by_ref.end()) {
                    for (const auto& rpin : it_list->second) {
                        const auto it = return_pad_v.find({t.ref, rpin});
                        if (it != return_pad_v.end() &&
                            (worst_rpin.empty() || it->second > worst_ret_v)) {
                            worst_ret_v = it->second;
                            worst_rpin = rpin;
                        }
                    }
                }
            }
            pr.dv_return_v = std::max(0.0, worst_ret_v - return_ref_v);
            pr.return_pin_used = worst_rpin;
        }

        pr.v_pin_v = res.v_source_min_v.value_or(0.0) - pr.dv_supply_v - pr.dv_return_v;
        if (pr.branch_kind == BranchKind::Power) {
            max_supply_drop_v = std::max(max_supply_drop_v, pr.dv_supply_v);
            max_return_drop_v = std::max(max_return_drop_v, pr.dv_return_v);
            if (!have_worst_pin || pr.v_pin_v < res.worst_pin_v) {
                have_worst_pin = true;
                res.worst_pin_v = pr.v_pin_v;
                res.worst_pin_id = pad_key(pr.ref, pr.pin);
            }
        }

        // Resolve V_min target priority: terminal > device-pin > device > case > part_cache.
        if (t.v_min_v) {
            pr.v_min_v = *t.v_min_v;
            pr.v_min_source = VminSource::Terminal;
        } else if (const auto it_dp = spec.device_v_min_v.find(pad_key(t.ref, t.pin));
                   it_dp != spec.device_v_min_v.end()) {
            pr.v_min_v = it_dp->second;
            pr.v_min_source = VminSource::Terminal;
        } else if (const auto it_d = spec.device_v_min_v.find(t.ref);
                   it_d != spec.device_v_min_v.end()) {
            pr.v_min_v = it_d->second;
            pr.v_min_source = VminSource::Device;
        } else if (spec.case_v_min_v) {
            pr.v_min_v = *spec.case_v_min_v;
            pr.v_min_source = VminSource::Case;
        } else if (part_vmin_by_ref != nullptr) {
            if (const auto it_c = part_vmin_by_ref->find(t.ref); it_c != part_vmin_by_ref->end()) {
                pr.v_min_v = it_c->second;
                pr.v_min_source = VminSource::PartCache;
            }
        }

        if (pr.branch_kind == BranchKind::Power && pr.v_min_v && res.v_source_min_v) {
            pr.vmin_checked = true;
            pr.margin_v = pr.v_pin_v - *pr.v_min_v;
            pr.vmin_passed = (pr.v_pin_v + 1e-12 >= *pr.v_min_v);
            if (!pr.vmin_passed) {
                ++res.vmin_failures;
                std::ostringstream msg;
                msg.imbue(std::locale::classic());
                msg << std::fixed << std::setprecision(4)
                    << "Pin " << pad_key(pr.ref, pr.pin) << " voltage " << pr.v_pin_v
                    << " V is below minimum " << *pr.v_min_v << " V (supply drop "
                    << pr.dv_supply_v * 1000.0 << " mV, return drop "
                    << pr.dv_return_v * 1000.0 << " mV).";
                res.findings.push_back(
                    {vmin_finding_code_name(VminFindingCode::PinUndervoltage), "error",
                     pad_key(pr.ref, pr.pin), msg.str()});
            }
        }

        // Kelvin-sense leg resistance check for sense pins.
        if (pr.branch_kind == BranchKind::Sense) {
            const PadRef kref = t.kelvin_reference.value_or(spec.reference);
            if (kref.ref == t.ref && kref.pin == t.pin) {
                res.error = "sense pin " + pad_key(t.ref, t.pin) + " matches its Kelvin reference";
                return res;
            }
            const auto kref_resolved = resolve_dc_terminal_pads(work, spec.net, kref.ref, kref.pin);
            if (!kref_resolved.ok) {
                res.error = "missing Kelvin reference pad " + pad_key(kref.ref, kref.pin) +
                            " on " + spec.net + ": " + kref_resolved.error;
                return res;
            }
            if (kref_resolved.pad_indices.size() > 1) any_multi_pad = true;
            const auto kref_loaded_it = supply_pad_res.find({kref.ref, kref.pin});
            if (kref_loaded_it != supply_pad_res.end()) {
                pr.loaded_sense_offset_mv = std::abs(kref_loaded_it->second->voltage_v - v_pad_sup) * 1000.0;
            } else {
                double sum_v = 0.0;
                int cnt_v = 0;
                for (std::size_t kidx : kref_resolved.pad_indices) {
                    if (const auto kv = sample_active_voltage(
                            *supply_dc, work.pads[kidx].layer, work.pads[kidx].center_um)) {
                        sum_v += *kv;
                        ++cnt_v;
                    }
                }
                if (cnt_v > 0) {
                    pr.loaded_sense_offset_mv = std::abs(sum_v / static_cast<double>(cnt_v) - v_pad_sup) * 1000.0;
                }
            }

            const std::optional<double> max_mohm =
                t.max_sense_mohm ? t.max_sense_mohm : spec.default_max_sense_mohm;
            if (t.is_sense || max_mohm.has_value()) {
                ThermalDcBoard kboard = work;
                kboard.pad_currents.clear();
                kboard.pad_currents.push_back({spec.net, t.ref, t.pin, -1.0, std::nullopt});
                kboard.pad_currents.push_back({spec.net, kref.ref, kref.pin, 1.0, 0.0});
                const auto kdc = solve_dc_net(kboard, spec.net, dc_opt, supply_temp_grid);
                if (!kdc.ok) {
                    res.error = "Kelvin sense solve failed for " + pad_key(t.ref, t.pin) +
                                ": " + kdc.error;
                    return res;
                }
                if (!kdc.assumptions.multi_pad_terminal_assumption.empty()) any_multi_pad = true;
                double v_kref = 0.0;
                double v_ksense = 0.0;
                for (const auto& kp : kdc.pads) {
                    if (kp.ref == kref.ref && kp.pin == kref.pin) v_kref = kp.voltage_v;
                    if (kp.ref == t.ref && kp.pin == t.pin) v_ksense = kp.voltage_v;
                }
                const double r_mohm = std::max(0.0, (v_kref - v_ksense) * 1000.0);
                pr.sense_leg_mohm = r_mohm;
                pr.max_sense_mohm = max_mohm;
                if (max_mohm.has_value()) {
                    pr.sense_resistance_checked = true;
                    pr.sense_resistance_passed = (r_mohm <= *max_mohm + 1e-9);
                    if (!pr.sense_resistance_passed) {
                        ++res.kelvin_sense_failures;
                        std::ostringstream msg;
                        msg.imbue(std::locale::classic());
                        msg << std::fixed << std::setprecision(2)
                            << "Kelvin sense leg " << pad_key(kref.ref, kref.pin) << " to "
                            << pad_key(t.ref, t.pin) << " resistance " << r_mohm
                            << " mOhm exceeds limit " << *max_mohm << " mOhm.";
                        res.findings.push_back(
                            {vmin_finding_code_name(VminFindingCode::KelvinSenseResistance), "error",
                             pad_key(t.ref, t.pin), msg.str()});
                    }
                }
            }
        }
        res.pins.push_back(std::move(pr));
    }

    if (any_multi_pad) {
        res.assumptions.multi_pad_terminal_assumption = kMultiPadIdealLinkAssumption;
    }

    res.supply_drop_mv = max_supply_drop_v * 1000.0;
    res.return_drop_mv = max_return_drop_v * 1000.0;

    // 7. Power-width track audit with sense-branch separation & split-pour neck detection.
    CurrentSizingConfig sizing_cfg;
    sizing_cfg.model = SizingModel::Ipc2152Universal;
    sizing_cfg.delta_t_c = spec.delta_t_c;
    sizing_cfg.ambient_temp_c = ga.ambient_c;

    // Precompute non-pour bridge components connecting distinct pour islands.
    std::vector<int> non_pour_comp(n_nodes, -1);
    std::vector<std::set<int>> bridge_comp_islands;
    std::vector<std::map<int, std::string>> bridge_comp_pour_id;
    {
        int cid = 0;
        std::vector<std::size_t> q;
        for (std::size_t u = off_t; u < n_nodes; ++u) {
            if (!in_power_core[u] || non_pour_comp[u] >= 0) continue;
            if (u < off_v && track_inside_pour[u - off_t]) continue;
            non_pour_comp[u] = cid;
            std::set<int> islands;
            std::map<int, std::string> island_pid;
            q.clear();
            q.push_back(u);
            for (std::size_t qh = 0; qh < q.size(); ++qh) {
                const std::size_t cur = q[qh];
                for (std::size_t nb : adj[cur]) {
                    if (nb >= off_z && nb < off_t) {
                        const int zi = static_cast<int>(nb - off_z);
                        const int root = pour_islands.find(zi);
                        islands.insert(root);
                        if (!island_pid.contains(root)) {
                            island_pid[root] = net_pours[static_cast<std::size_t>(zi)]->id.empty()
                                                   ? ("pour_" + std::to_string(zi))
                                                   : net_pours[static_cast<std::size_t>(zi)]->id;
                        }
                    } else if (nb >= off_t && in_power_core[nb] && non_pour_comp[nb] < 0) {
                        if (nb < off_v && track_inside_pour[nb - off_t]) continue;
                        non_pour_comp[nb] = cid;
                        q.push_back(nb);
                    }
                }
            }
            bridge_comp_islands.push_back(std::move(islands));
            bridge_comp_pour_id.push_back(std::move(island_pid));
            ++cid;
        }
    }

    // Compute minimum bounding dimension per pour island for split-pour neck ratio.
    std::map<int, double> island_min_span_um;
    for (std::size_t zi = 0; zi < nZ; ++zi) {
        const Box bb = pour_bbox(*net_pours[zi]);
        const double span = std::min(bb.x1 - bb.x0, bb.y1 - bb.y0);
        const int root = pour_islands.find(static_cast<int>(zi));
        auto it = island_min_span_um.find(root);
        if (it == island_min_span_um.end() || span > it->second) {
            island_min_span_um[root] = span;
        }
    }

    int split_pour_neck_failures = 0;
    for (std::size_t ti = 0; ti < nT; ++ti) {
        const auto& tr = *net_tracks[ti];
        const std::size_t node = off_t + ti;
        TrackBranchAudit ta;
        ta.track_id = tr.id.empty() ? ("track_" + std::to_string(ti)) : tr.id;
        ta.net = tr.net;
        ta.layer = tr.layer;
        ta.layer_name = (tr.layer >= 0 && tr.layer < ga.num_layers)
                            ? ga.layer_names[static_cast<std::size_t>(tr.layer)]
                            : "unknown";
        ta.start_um = tr.start_um;
        ta.end_um = tr.end_um;
        ta.width_um = tr.width_um;
        ta.length_um = norm(tr.end_um - tr.start_um);
        ta.inside_pour = track_inside_pour[ti];

        const auto flow = measure_track_flow(work, *supply_dc, supply_temp_grid, net_pours, tr, ta.inside_pour);
        ta.carried_current_a = flow.current_a;
        ta.voltage_drop_mv = flow.voltage_drop_mv;
        ta.linear_density_a_mm = flow.linear_density_a_mm;

        const bool is_outer = (tr.layer == 0 || tr.layer == num_layers - 1);
        const double t_cu = work.stackup.layer_thickness_um[static_cast<std::size_t>(tr.layer)];
        ta.ampacity_a = compute_trace_ampacity_safe(tr.width_um, t_cu, is_outer, sizing_cfg);

        const bool sense_branch =
            !in_power_core[node] ||
            (!ta.inside_pour && ta.carried_current_a <= spec.sense_current_threshold_a);
        ta.branch_kind = sense_branch ? BranchKind::Sense : BranchKind::Power;

        if (ta.branch_kind == BranchKind::Sense) {
            ta.ampacity_passed = true;
            ta.reason = "Sense or high-impedance branch excluded from rail-current width check.";
            ++res.sense_tracks_exempt;
        } else if (ta.inside_pour) {
            ta.ampacity_passed = true;
            ta.reason = "Track lies inside a same-net copper pour.";
        } else {
            ta.ampacity_passed = (ta.carried_current_a <= ta.ampacity_a + 1e-9);
            if (!ta.ampacity_passed) {
                ++res.power_track_failures;
                std::ostringstream msg;
                msg.imbue(std::locale::classic());
                msg << std::fixed << std::setprecision(3)
                    << "Power track " << ta.track_id << " (" << ta.width_um * 1e-3 << " mm on "
                    << ta.layer_name << ") carries " << ta.carried_current_a
                    << " A above IPC-2152 limit " << ta.ampacity_a << " A.";
                ta.reason = msg.str();
                res.findings.push_back(
                    {vmin_finding_code_name(VminFindingCode::PowerTrackAmpacity), "error",
                     ta.track_id, ta.reason});
            } else {
                ta.reason = "Power track current is within IPC-2152 limit.";
            }

            // Detect split-pour series bridge neck or high-drop series track neck.
            const int bcomp = non_pour_comp[node];
            bool flagged_split_bridge = false;
            if (bcomp >= 0 && bridge_comp_islands[static_cast<std::size_t>(bcomp)].size() >= 2) {
                const auto& islands = bridge_comp_islands[static_cast<std::size_t>(bcomp)];
                auto it_isl = islands.begin();
                const int ia = *it_isl++;
                const int ib = *it_isl;
                const double min_span = std::min(island_min_span_um[ia], island_min_span_um[ib]);
                const bool meaningful_i =
                    ta.carried_current_a >= std::max(spec.sense_current_threshold_a, 0.05 * total_load_a);
                if (meaningful_i && tr.width_um < 0.5 * min_span &&
                    (!ta.ampacity_passed || ta.voltage_drop_mv >= 5.0 || tr.width_um < 500.0)) {
                    flagged_split_bridge = true;
                    ++split_pour_neck_failures;
                    const auto& pids = bridge_comp_pour_id[static_cast<std::size_t>(bcomp)];
                    SeriesNeckFinding nf;
                    nf.kind = NeckKind::SplitPourBridge;
                    nf.net = tr.net;
                    nf.layer = tr.layer;
                    nf.layer_name = ta.layer_name;
                    nf.element_id = ta.track_id;
                    nf.pour_a_id = pids.at(ia);
                    nf.pour_b_id = pids.at(ib);
                    nf.start_um = tr.start_um;
                    nf.end_um = tr.end_um;
                    nf.width_um = tr.width_um;
                    nf.length_um = ta.length_um;
                    nf.current_a = ta.carried_current_a;
                    nf.voltage_drop_mv = ta.voltage_drop_mv;
                    nf.linear_density_a_mm = ta.linear_density_a_mm;
                    std::ostringstream msg;
                    msg.imbue(std::locale::classic());
                    msg << std::fixed << std::setprecision(2)
                        << "Thin series track " << ta.track_id << " (" << tr.width_um * 1e-3
                        << " mm x " << ta.length_um * 1e-3 << " mm) bridges split pours "
                        << nf.pour_a_id << " and " << nf.pour_b_id << " with "
                        << ta.carried_current_a << " A and " << ta.voltage_drop_mv << " mV drop.";
                    nf.reason = msg.str();
                    res.findings.push_back(
                        {vmin_finding_code_name(VminFindingCode::SeriesPourNeck), "error",
                         ta.track_id, nf.reason});
                    res.series_necks.push_back(std::move(nf));
                }
            }
            if (!flagged_split_bridge &&
                (!ta.ampacity_passed ||
                 ta.voltage_drop_mv >= 25.0 ||
                 (res.v_source_min_v && ta.voltage_drop_mv >= 20.0 * (*res.v_source_min_v)))) {
                SeriesNeckFinding nf;
                nf.kind = NeckKind::SeriesTrackNeck;
                nf.net = tr.net;
                nf.layer = tr.layer;
                nf.layer_name = ta.layer_name;
                nf.element_id = ta.track_id;
                nf.start_um = tr.start_um;
                nf.end_um = tr.end_um;
                nf.width_um = tr.width_um;
                nf.length_um = ta.length_um;
                nf.current_a = ta.carried_current_a;
                nf.voltage_drop_mv = ta.voltage_drop_mv;
                nf.linear_density_a_mm = ta.linear_density_a_mm;
                std::ostringstream msg;
                msg.imbue(std::locale::classic());
                msg << std::fixed << std::setprecision(2)
                    << "Series power track neck " << ta.track_id << " (" << tr.width_um * 1e-3
                    << " mm x " << ta.length_um * 1e-3 << " mm) carries " << ta.carried_current_a
                    << " A with " << ta.voltage_drop_mv << " mV drop.";
                nf.reason = msg.str();
                res.series_necks.push_back(std::move(nf));
            }
        }
        res.track_audits.push_back(std::move(ta));
    }

    // Check for single-pour internal constriction using min-cut bottleneck when pours exist.
    if (nZ > 0 && split_pour_neck_failures == 0 && total_load_a > spec.sense_current_threshold_a) {
        std::vector<PadRef> srcs{spec.reference};
        std::vector<PadRef> dsts;
        for (std::size_t ti = 0; ti < spec.terminals.size(); ++ti) {
            if (term_branch[ti] == BranchKind::Power && spec.terminals[ti].current_a < 0.0) {
                dsts.push_back({spec.terminals[ti].ref, spec.terminals[ti].pin});
            }
        }
        if (!dsts.empty()) {
            ThermalDcOptions bn_opt = dc_opt;
            bn_opt.ipc2152_delta_t_c = spec.delta_t_c;
            const auto bn = find_current_bottleneck(work, spec.net, srcs, dsts, total_load_a, bn_opt);
            if (bn.ok && bn.connected && bn.primary_kind == BottleneckPrimitiveKind::PourNeck &&
                bn.required_width_um > 0.0 && bn.equivalent_width_um + 1e-6 < bn.required_width_um) {
                ++split_pour_neck_failures;
                SeriesNeckFinding nf;
                nf.kind = NeckKind::PourConstriction;
                nf.net = spec.net;
                nf.layer = bn.bottleneck_layer;
                nf.layer_name = (bn.bottleneck_layer >= 0 && bn.bottleneck_layer < ga.num_layers)
                                    ? ga.layer_names[static_cast<std::size_t>(bn.bottleneck_layer)]
                                    : "unknown";
                nf.element_id = "pour_constriction";
                nf.start_um = bn.bottleneck_pos_um;
                nf.end_um = bn.bottleneck_pos_um;
                nf.width_um = bn.equivalent_width_um;
                nf.current_a = total_load_a;
                std::ostringstream msg;
                msg.imbue(std::locale::classic());
                msg << std::fixed << std::setprecision(3)
                    << "Pour constriction on " << nf.layer_name << " has equivalent width "
                    << bn.equivalent_width_um * 1e-3 << " mm below required "
                    << bn.required_width_um * 1e-3 << " mm for " << total_load_a << " A.";
                nf.reason = msg.str();
                res.findings.push_back(
                    {vmin_finding_code_name(VminFindingCode::SeriesPourNeck), "error",
                     nf.element_id, nf.reason});
                res.series_necks.push_back(std::move(nf));
            }
        }
    }
    res.series_neck_count = static_cast<int>(res.series_necks.size());

    // 8. Parallel stitching-via clustering and cluster-shared ampacity audit.
    const auto& solved_vias = supply_dc->vias;
    const std::size_t n_sv = std::min(nV, solved_vias.size());
    if (n_sv > 0) {
        Dsu via_dsu(n_sv);
        for (std::size_t i = 0; i < n_sv; ++i) {
            const auto& vi = solved_vias[i];
            for (std::size_t j = i + 1; j < n_sv; ++j) {
                const auto& vj = solved_vias[j];
                const bool span_overlap = std::max(vi.top_layer, vj.top_layer) <
                                          std::min(vi.bot_layer, vj.bot_layer);
                if (!span_overlap) continue;
                bool parallel = (norm(vi.pos_um - vj.pos_um) <= spec.via_cluster_pitch_um);
                if (!parallel && via_pours[i].size() >= 2 && via_pours[i] == via_pours[j]) {
                    parallel = true;
                }
                if (parallel) via_dsu.unite(static_cast<int>(i), static_cast<int>(j));
            }
        }

        std::map<int, std::vector<std::size_t>> clusters;
        for (std::size_t i = 0; i < n_sv; ++i) {
            clusters[via_dsu.find(static_cast<int>(i))].push_back(i);
        }

        int cid = 0;
        for (const auto& [root, members] : clusters) {
            (void)root;
            ViaClusterAudit vc;
            vc.cluster_id = cid++;
            vc.net = spec.net;
            vc.via_count = static_cast<int>(members.size());
            vc.top_layer = solved_vias[members.front()].top_layer;
            vc.bot_layer = solved_vias[members.front()].bot_layer;

            double sum_x = 0.0;
            double sum_y = 0.0;
            double min_single_amp = std::numeric_limits<double>::infinity();
            double sum_amp = 0.0;
            bool any_in_power_core = false;

            for (std::size_t idx : members) {
                const auto& sv = solved_vias[idx];
                vc.top_layer = std::min(vc.top_layer, sv.top_layer);
                vc.bot_layer = std::max(vc.bot_layer, sv.bot_layer);
                vc.via_ids.push_back(sv.id);
                vc.total_current_a += sv.current_a;
                vc.max_via_current_a = std::max(vc.max_via_current_a, sv.current_a);
                sum_x += sv.pos_um.x;
                sum_y += sv.pos_um.y;
                if (in_power_core[off_v + idx]) any_in_power_core = true;

                ViaBarrelSpec vspec;
                vspec.drill_um = sv.drill_um;
                vspec.copper_filled = sv.copper_filled;
                vspec.plating_thickness_um = sv.plating_um;
                vspec.barrel_span_length_um = stackup_via_span_um(work.stackup, sv.top_layer, sv.bot_layer);
                vspec.span_source = ThicknessSource::Stackup;
                vspec.from_layer = ga.layer_names[static_cast<std::size_t>(sv.top_layer)];
                vspec.to_layer = ga.layer_names[static_cast<std::size_t>(sv.bot_layer)];
                const auto vamp = via_barrel_ampacity_a(vspec, sizing_cfg);
                const double amp = vamp.resolved ? vamp.ampacity_a : 0.0;
                min_single_amp = std::min(min_single_amp, amp);
                sum_amp += amp;
            }
            std::sort(vc.via_ids.begin(), vc.via_ids.end());
            vc.centroid_um = {sum_x / static_cast<double>(members.size()),
                              sum_y / static_cast<double>(members.size())};
            vc.top_layer_name = ga.layer_names[static_cast<std::size_t>(vc.top_layer)];
            vc.bot_layer_name = ga.layer_names[static_cast<std::size_t>(vc.bot_layer)];
            vc.single_via_ampacity_a = std::isfinite(min_single_amp) ? min_single_amp : 0.0;
            vc.cluster_ampacity_a = sum_amp * spec.parallel_via_sharing_factor;

            const bool is_sense_cluster =
                !any_in_power_core || vc.total_current_a <= spec.sense_current_threshold_a;
            vc.branch_kind = is_sense_cluster ? BranchKind::Sense : BranchKind::Power;

            if (vc.branch_kind == BranchKind::Sense) {
                vc.ampacity_passed = true;
                vc.reason = "Sense or unloaded via cluster excluded from rail-current via check.";
                ++res.sense_via_clusters_exempt;
            } else {
                vc.ampacity_passed =
                    (vc.total_current_a <= vc.cluster_ampacity_a + 1e-9) &&
                    (vc.max_via_current_a <= vc.single_via_ampacity_a + 1e-9);
                if (!vc.ampacity_passed) {
                    ++res.via_cluster_failures;
                    std::ostringstream msg;
                    msg.imbue(std::locale::classic());
                    msg << std::fixed << std::setprecision(3)
                        << "Via cluster " << vc.cluster_id << " (" << vc.via_count << " vias, "
                        << vc.top_layer_name << " to " << vc.bot_layer_name << ") carries "
                        << vc.total_current_a << " A (peak via " << vc.max_via_current_a
                        << " A) against cluster capacity " << vc.cluster_ampacity_a
                        << " A (single via " << vc.single_via_ampacity_a << " A).";
                    vc.reason = msg.str();
                    res.findings.push_back(
                        {vmin_finding_code_name(VminFindingCode::ViaClusterAmpacity), "error",
                         "via_cluster_" + std::to_string(vc.cluster_id), vc.reason});
                } else {
                    vc.reason = "Parallel via cluster shares current within IPC-2152 barrel limit.";
                }
            }
            res.via_clusters.push_back(std::move(vc));
        }
    }

    add_pin_voltage_findings(res);
    res.ok = true;
    const bool barrels_ok = !spec.strict_via_current ||
        std::all_of(res.via_currents.begin(), res.via_currents.end(),
                    [](const ViaCurrentReport& report) { return report.passed(); });
    const bool jumpers_ok = std::none_of(res.jumpers.begin(), res.jumpers.end(),
                                         [](const auto& row) { return row.over_current; });
    res.passed = (barrels_ok && jumpers_ok && res.vmin_failures == 0 &&
                  pin_voltages_passed(res.pin_voltage_checks) &&
                  res.kelvin_sense_failures == 0 &&
                  res.power_track_failures == 0 &&
                  res.via_cluster_failures == 0 &&
                  split_pour_neck_failures == 0);
    return res;
}

std::string format_vmin_signoff_json(const VminCaseSignoffResult& res) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{";
    o << "\"schema_version\":" << kVminSignoffSchemaVersion << ",";
    o << "\"disclaimer\":" << json_escape(res.disclaimer.empty() ? kThermalDcDisclaimer : res.disclaimer) << ",";
    o << "\"name\":" << json_escape(res.name) << ",";
    o << "\"net\":" << json_escape(res.net) << ",";
    o << "\"ok\":" << (res.ok ? "true" : "false") << ",";
    o << "\"passed\":" << (res.passed ? "true" : "false") << ",";
    o << "\"error\":" << (res.error.empty() ? "null" : json_escape(res.error)) << ",";
    o << "\"v_source_nom_v\":" << json_opt_num(res.v_source_nom_v) << ",";
    o << "\"v_source_min_v\":" << json_opt_num(res.v_source_min_v) << ",";
    o << "\"total_load_current_a\":" << json_num(res.total_load_current_a) << ",";
    o << "\"supply_drop_mv\":" << json_num(res.supply_drop_mv) << ",";
    o << "\"return_drop_mv\":" << json_num(res.return_drop_mv) << ",";
    o << "\"worst_pin_v\":" << json_num(res.worst_pin_v) << ",";
    o << "\"worst_pin_id\":" << json_escape(res.worst_pin_id) << ",";

    // Assumptions (Decision 39 + copper weights, via wall, temperature, grid pitch).
    const auto& a = res.assumptions;
    o << "\"assumptions\":{"
      << "\"disclaimer\":" << json_escape(a.disclaimer.empty() ? kThermalDcDisclaimer : a.disclaimer) << ","
      << "\"ambient_c\":" << json_num(a.ambient_c) << ","
      << "\"max_solved_temp_c\":" << json_num(a.max_solved_temp_c) << ","
      << "\"via_wall_um\":" << json_num(a.via_wall_um) << ","
      << "\"grid_pitch_um\":" << json_num(a.grid_pitch_um) << ","
      << "\"dx_um\":" << json_num(a.dx_um) << ","
      << "\"dy_um\":" << json_num(a.dy_um) << ","
      << "\"delta_t_c\":" << json_num(a.delta_t_c) << ","
      << "\"sense_current_threshold_a\":" << json_num(a.sense_current_threshold_a) << ","
      << "\"via_cluster_pitch_um\":" << json_num(a.via_cluster_pitch_um) << ","
      << "\"include_return_drop\":" << (a.include_return_drop ? "true" : "false") << ","
      << "\"return_net\":" << (a.return_net.empty() ? "null" : json_escape(a.return_net)) << ","
      << "\"coupled_thermal\":" << (a.coupled_thermal ? "true" : "false") << ","
      << "\"layers\":[";
    for (std::size_t l = 0; l < a.layer_names.size(); ++l) {
        if (l) o << ",";
        o << "{\"name\":" << json_escape(a.layer_names[l])
          << ",\"copper_um\":" << json_num(l < a.layer_thickness_um.size() ? a.layer_thickness_um[l] : 0.0)
          << ",\"copper_source\":" << json_escape(l < a.layer_thickness_source.size() ? a.layer_thickness_source[l] : "unknown")
          << "}";
    }
    o << "]";
    if (!a.multi_pad_terminal_assumption.empty()) {
        o << ",\"multi_pad_terminal_assumption\":" << json_escape(a.multi_pad_terminal_assumption);
    }
    o << "},";

    // Summary counters.
    o << "\"counts\":{"
      << "\"vmin_failures\":" << res.vmin_failures << ","
      << "\"kelvin_sense_failures\":" << res.kelvin_sense_failures << ","
      << "\"power_track_failures\":" << res.power_track_failures << ","
      << "\"sense_tracks_exempt\":" << res.sense_tracks_exempt << ","
      << "\"via_cluster_failures\":" << res.via_cluster_failures << ","
      << "\"sense_via_clusters_exempt\":" << res.sense_via_clusters_exempt << ","
      << "\"series_neck_count\":" << res.series_neck_count
      << "},";

    auto write_pad_shares_json = [&](const std::vector<DcPadShare>& shares) {
        o << "[";
        for (std::size_t k = 0; k < shares.size(); ++k) {
            const auto& sh = shares[k];
            if (k) o << ",";
            const std::string lname =
                (sh.layer >= 0 && static_cast<std::size_t>(sh.layer) < a.layer_names.size())
                    ? a.layer_names[static_cast<std::size_t>(sh.layer)]
                    : "unknown";
            o << "{\"layer\":" << json_escape(lname)
              << ",\"x_um\":" << json_num(sh.center_um.x)
              << ",\"y_um\":" << json_num(sh.center_um.y)
              << ",\"current_a\":" << json_num(sh.current_a)
              << ",\"voltage_v\":" << json_num(sh.voltage_v) << "}";
        }
        o << "]";
    };

    // Pins.
    o << "\"pins\":[";
    for (std::size_t i = 0; i < res.pins.size(); ++i) {
        const auto& p = res.pins[i];
        if (i) o << ",";
        o << "{"
          << "\"ref\":" << json_escape(p.ref) << ","
          << "\"pin\":" << json_escape(p.pin) << ","
          << "\"layer\":" << p.layer << ","
          << "\"x_um\":" << json_num(p.center_um.x) << ","
          << "\"y_um\":" << json_num(p.center_um.y) << ","
          << "\"branch\":" << json_escape(branch_kind_name(p.branch_kind)) << ","
          << "\"current_a\":" << json_num(p.current_a) << ","
          << "\"dv_supply_mv\":" << json_num(p.dv_supply_v * 1000.0) << ","
          << "\"dv_return_mv\":" << json_num(p.dv_return_v * 1000.0) << ","
          << "\"v_pin_v\":" << json_num(p.v_pin_v) << ","
          << "\"v_min_v\":" << json_opt_num(p.v_min_v) << ","
          << "\"v_min_source\":" << json_escape(vmin_source_name(p.v_min_source)) << ","
          << "\"margin_v\":" << json_opt_num(p.margin_v) << ","
          << "\"vmin_checked\":" << (p.vmin_checked ? "true" : "false") << ","
          << "\"vmin_passed\":" << (p.vmin_passed ? "true" : "false") << ","
          << "\"return_pin\":" << (p.return_pin_used.empty() ? "null" : json_escape(p.return_pin_used)) << ","
          << "\"sense_leg_mohm\":" << json_opt_num(p.sense_leg_mohm) << ","
          << "\"max_sense_mohm\":" << json_opt_num(p.max_sense_mohm) << ","
          << "\"loaded_sense_offset_mv\":" << json_num(p.loaded_sense_offset_mv) << ","
          << "\"sense_resistance_checked\":" << (p.sense_resistance_checked ? "true" : "false") << ","
          << "\"sense_resistance_passed\":" << (p.sense_resistance_passed ? "true" : "false");
        if (p.pad_count > 1) {
            o << ",\"pad_count\":" << p.pad_count << ",\"pads\":";
            write_pad_shares_json(p.pad_shares);
        }
        o << "}";
    }
    o << "],";
    if (res.reference_terminal) {
        const auto& rt = *res.reference_terminal;
        o << "\"reference_terminal\":{"
          << "\"ref\":" << json_escape(rt.ref) << ","
          << "\"pin\":" << json_escape(rt.pin) << ","
          << "\"current_a\":" << json_num(rt.current_a) << ","
          << "\"voltage_v\":" << json_num(rt.voltage_v) << ","
          << "\"pad_count\":" << rt.pad_count << ","
          << "\"pads\":";
        write_pad_shares_json(rt.pad_shares);
        o << "},";
    }
    if (!res.return_terminals.empty()) {
        o << "\"return_terminals\":[";
        for (std::size_t i = 0; i < res.return_terminals.size(); ++i) {
            const auto& rt = res.return_terminals[i];
            if (i) o << ",";
            o << "{\"ref\":" << json_escape(rt.ref) << ","
              << "\"pin\":" << json_escape(rt.pin) << ","
              << "\"current_a\":" << json_num(rt.current_a) << ","
              << "\"voltage_v\":" << json_num(rt.voltage_v) << ","
              << "\"pad_count\":" << rt.pad_count << ","
              << "\"pads\":";
            write_pad_shares_json(rt.pad_shares);
            o << "}";
        }
        o << "],";
    }

    // Track audits.
    o << "\"track_audits\":[";
    for (std::size_t i = 0; i < res.track_audits.size(); ++i) {
        const auto& t = res.track_audits[i];
        if (i) o << ",";
        o << "{"
          << "\"track_id\":" << json_escape(t.track_id) << ","
          << "\"layer\":" << json_escape(t.layer_name) << ","
          << "\"width_um\":" << json_num(t.width_um) << ","
          << "\"length_um\":" << json_num(t.length_um) << ","
          << "\"branch\":" << json_escape(branch_kind_name(t.branch_kind)) << ","
          << "\"carried_current_a\":" << json_num(t.carried_current_a) << ","
          << "\"ampacity_a\":" << json_num(t.ampacity_a) << ","
          << "\"voltage_drop_mv\":" << json_num(t.voltage_drop_mv) << ","
          << "\"linear_density_a_mm\":" << json_num(t.linear_density_a_mm) << ","
          << "\"inside_pour\":" << (t.inside_pour ? "true" : "false") << ","
          << "\"ampacity_passed\":" << (t.ampacity_passed ? "true" : "false") << ","
          << "\"reason\":" << json_escape(t.reason)
          << "}";
    }
    o << "],";

    // Parallel via clusters.
    o << "\"via_clusters\":[";
    for (std::size_t i = 0; i < res.via_clusters.size(); ++i) {
        const auto& vc = res.via_clusters[i];
        if (i) o << ",";
        o << "{"
          << "\"cluster_id\":" << vc.cluster_id << ","
          << "\"top_layer\":" << json_escape(vc.top_layer_name) << ","
          << "\"bot_layer\":" << json_escape(vc.bot_layer_name) << ","
          << "\"x_um\":" << json_num(vc.centroid_um.x) << ","
          << "\"y_um\":" << json_num(vc.centroid_um.y) << ","
          << "\"via_count\":" << vc.via_count << ","
          << "\"via_ids\":[";
        for (std::size_t k = 0; k < vc.via_ids.size(); ++k) {
            if (k) o << ",";
            o << json_escape(vc.via_ids[k]);
        }
        o << "],"
          << "\"branch\":" << json_escape(branch_kind_name(vc.branch_kind)) << ","
          << "\"total_current_a\":" << json_num(vc.total_current_a) << ","
          << "\"max_via_current_a\":" << json_num(vc.max_via_current_a) << ","
          << "\"single_via_ampacity_a\":" << json_num(vc.single_via_ampacity_a) << ","
          << "\"cluster_ampacity_a\":" << json_num(vc.cluster_ampacity_a) << ","
          << "\"ampacity_passed\":" << (vc.ampacity_passed ? "true" : "false") << ","
          << "\"reason\":" << json_escape(vc.reason)
          << "}";
    }
    o << "],";

    // Jumper ratings and series necks.
    if (!res.jumpers.empty()) o << "\"jumpers\":" << format_jumpers_json(res.jumpers) << ",";
    o << "\"series_necks\":[";
    for (std::size_t i = 0; i < res.series_necks.size(); ++i) {
        const auto& n = res.series_necks[i];
        if (i) o << ",";
        o << "{"
          << "\"kind\":" << json_escape(neck_kind_name(n.kind)) << ","
          << "\"layer\":" << json_escape(n.layer_name) << ","
          << "\"element_id\":" << json_escape(n.element_id) << ","
          << "\"pour_a_id\":" << (n.pour_a_id.empty() ? "null" : json_escape(n.pour_a_id)) << ","
          << "\"pour_b_id\":" << (n.pour_b_id.empty() ? "null" : json_escape(n.pour_b_id)) << ","
          << "\"width_um\":" << json_num(n.width_um) << ","
          << "\"length_um\":" << json_num(n.length_um) << ","
          << "\"current_a\":" << json_num(n.current_a) << ","
          << "\"voltage_drop_mv\":" << json_num(n.voltage_drop_mv) << ","
          << "\"linear_density_a_mm\":" << json_num(n.linear_density_a_mm) << ","
          << "\"reason\":" << json_escape(n.reason)
          << "}";
    }
    o << "],";

    if (!res.pin_voltage_checks.empty())
        o << "\"pin_voltage_limits\":" << format_pin_voltage_json(res.pin_voltage_checks) << ",";

    // Findings.
    o << "\"findings\":[";
    for (std::size_t i = 0; i < res.findings.size(); ++i) {
        const auto& f = res.findings[i];
        if (i) o << ",";
        o << "{"
          << "\"code\":" << json_escape(f.code) << ","
          << "\"severity\":" << json_escape(f.severity) << ","
          << "\"element\":" << json_escape(f.element) << ","
          << "\"message\":" << json_escape(f.message)
          << "}";
    }
    o << "]}";
    return o.str();
}

std::string format_vmin_signoff_list_json(const std::vector<VminCaseSignoffResult>& results) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (std::size_t i = 0; i < results.size(); ++i) {
        if (i) o << ",";
        o << format_vmin_signoff_json(results[i]);
    }
    o << "]";
    return o.str();
}

std::string render_vmin_signoff_html(const VminCaseSignoffResult& res) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3);
    const auto& a = res.assumptions;
    o << "<section class=\"vmin-signoff\"><h3>V_min sign-off: " << html_escape(res.name)
      << " &middot; <code>" << html_escape(res.net) << "</code> &mdash; "
      << (res.passed ? "PASS" : "FAIL") << "</h3>";
    o << "<p>" << html_escape(a.disclaimer.empty() ? kThermalDcDisclaimer : a.disclaimer)
      << " &middot; Ambient " << a.ambient_c << " C (peak " << a.max_solved_temp_c
      << " C) &middot; Via wall " << a.via_wall_um << " &micro;m &middot; Grid "
      << a.dx_um << " &times; " << a.dy_um << " &micro;m";
    if (a.include_return_drop && !a.return_net.empty()) {
        o << " &middot; Return net <code>" << html_escape(a.return_net) << "</code>";
    }
    o << "</p><ul>";
    for (std::size_t l = 0; l < a.layer_names.size(); ++l) {
        o << "<li>" << html_escape(a.layer_names[l]) << ": "
          << (l < a.layer_thickness_um.size() ? a.layer_thickness_um[l] : 0.0)
          << " &micro;m (" << html_escape(l < a.layer_thickness_source.size() ? a.layer_thickness_source[l] : "unknown")
          << ")</li>";
    }
    o << "</ul><table><thead><tr><th>Pin</th><th>Branch</th><th>I (A)</th>"
      << "<th>dV_sup (mV)</th><th>dV_ret (mV)</th><th>V_pin (V)</th>"
      << "<th>V_min (V)</th><th>Sense R (mOhm)</th><th>Status</th></tr></thead><tbody>";
    for (const auto& p : res.pins) {
        const bool pin_ok = p.vmin_passed && p.sense_resistance_passed;
        o << "<tr><td><code>" << html_escape(pad_key(p.ref, p.pin)) << "</code></td><td>"
          << branch_kind_name(p.branch_kind) << "</td><td>" << p.current_a << "</td><td>"
          << p.dv_supply_v * 1000.0 << "</td><td>" << p.dv_return_v * 1000.0 << "</td><td>"
          << p.v_pin_v << "</td><td>";
        if (p.v_min_v) {
            o << *p.v_min_v << " (" << vmin_source_name(p.v_min_source) << ")";
        } else {
            o << "n/a";
        }
        o << "</td><td>";
        if (p.sense_leg_mohm) {
            o << *p.sense_leg_mohm;
            if (p.max_sense_mohm) o << " / " << *p.max_sense_mohm;
        } else {
            o << "n/a";
        }
        o << "</td><td>" << (pin_ok ? "PASS" : "FAIL") << "</td></tr>";
    }
    o << "</tbody></table>";
    for (const auto& row : res.jumpers) {
        o << "<p>Jumper " << html_escape(row.part.ref) << " on " << html_escape(row.net)
          << " carries " << row.current_a << " A. The rating is " << row.part.rated_a
          << " A. The voltage drop is " << row.drop_v * 1000 << " mV. The loss is "
          << row.loss_w << " W. " << (row.over_current ? "FAIL" : "PASS") << "</p>";
    }
    if (!a.multi_pad_terminal_assumption.empty()) {
        o << "<p>" << html_escape(a.multi_pad_terminal_assumption) << "</p>"
          << "<table><thead><tr><th>Terminal</th><th>Role</th><th>Pads</th><th>Total I (A)</th>"
          << "<th>Pad layer</th><th>Pad (x, y) &micro;m</th><th>Pad I (A)</th></tr></thead><tbody>";
        auto emit_rows = [&](const std::string& ref, const std::string& pin, const char* role,
                             int count, double total_i, const std::vector<DcPadShare>& shares) {
            for (const auto& sh : shares) {
                const std::string lname =
                    (sh.layer >= 0 && static_cast<std::size_t>(sh.layer) < a.layer_names.size())
                        ? a.layer_names[static_cast<std::size_t>(sh.layer)]
                        : "unknown";
                o << "<tr><td><code>" << html_escape(pad_key(ref, pin)) << "</code></td><td>"
                  << role << "</td><td>" << count << "</td><td>" << total_i << "</td><td>"
                  << html_escape(lname) << "</td><td>(" << sh.center_um.x << ", " << sh.center_um.y
                  << ")</td><td>" << sh.current_a << "</td></tr>";
            }
        };
        if (res.reference_terminal) {
            const auto& rt = *res.reference_terminal;
            emit_rows(rt.ref, rt.pin, "reference", rt.pad_count, rt.current_a, rt.pad_shares);
        }
        for (const auto& p : res.pins) {
            if (p.pad_count > 1) {
                emit_rows(p.ref, p.pin, branch_kind_name(p.branch_kind), p.pad_count, p.current_a, p.pad_shares);
            }
        }
        for (const auto& rt : res.return_terminals) {
            emit_rows(rt.ref, rt.pin, "return", rt.pad_count, rt.current_a, rt.pad_shares);
        }
        o << "</tbody></table>";
    }
    if (!res.via_clusters.empty()) {
        o << "<p>Via clusters: " << res.via_clusters.size()
          << " (failures: " << res.via_cluster_failures
          << ", sense exempt: " << res.sense_via_clusters_exempt << ")</p>";
    }
    if (!res.series_necks.empty()) {
        o << "<ul>";
        for (const auto& n : res.series_necks) {
            o << "<li><code>" << neck_kind_name(n.kind) << "</code>: "
              << html_escape(n.reason) << "</li>";
        }
        o << "</ul>";
    }
    if (!res.pin_voltage_checks.empty()) o << render_pin_voltage_html(res.pin_voltage_checks);
    if (!res.findings.empty()) {
        o << "<ul>";
        for (const auto& f : res.findings) {
            o << "<li><code>" << html_escape(f.code) << "</code> (" << html_escape(f.severity)
              << "): " << html_escape(f.message) << "</li>";
        }
        o << "</ul>";
    }
    o << "</section>";
    return o.str();
}

}  // namespace kr
