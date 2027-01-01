// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/parallel_runs.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {

const char* parallel_run_finding_kind_name(ParallelRunFindingKind kind) {
    switch (kind) {
        case ParallelRunFindingKind::LengthExceeded: return "parallel-run.length-exceeded";
        case ParallelRunFindingKind::CouplingExceeded: return "parallel-run.coupling-exceeded";
        case ParallelRunFindingKind::Unassessed: return "parallel-run.unassessed";
    }
    return "parallel-run.length-exceeded";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEulerE = 2.71828182845904523536;
constexpr double kEpsUm = 1e-6;
constexpr double kDefaultScanMaxGapUm = 1500.0;
constexpr double kMaxArcChordAngleDeg = 2.0;

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool glob_match(std::string_view pattern, std::string_view text) {
    std::size_t pi = 0;
    std::size_t ti = 0;
    std::size_t star_p = std::string_view::npos;
    std::size_t star_t = 0;
    while (ti < text.size()) {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string_view::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

bool matches_any_pattern(const std::vector<std::string>& patterns, std::string_view text) {
    for (const auto& p : patterns) {
        if (glob_match(p, text)) return true;
    }
    return false;
}

std::string format_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, decimals);
    if (ec != std::errc{}) return "0";
    std::string s(buf, ptr);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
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
        } else if (c < 0x20) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "null";
    return format_num(v, decimals);
}

std::string json_opt_num(const std::optional<double>& v, double scale = 1.0, int decimals = 4) {
    if (!v || !std::isfinite(*v)) return "null";
    return json_num(*v * scale, decimals);
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

bool is_common_reference_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty()) return false;
    return low == "gnd" || low == "agnd" || low == "dgnd" || low == "pgnd" || low == "vss" ||
           low == "vdd" || low == "vcc" || low == "gndd" || low == "gnda" || low == "gndpwr" ||
           low.find("gnd") != std::string::npos || low.find("vss") != std::string::npos ||
           low.rfind("+3v", 0) == 0 || low.rfind("+5v", 0) == 0 || low.rfind("+12v", 0) == 0 ||
           low.rfind("+1", 0) == 0 || low.rfind("+2", 0) == 0;
}

std::set<std::string> detect_reference_nets(const KiCadPcb& pcb,
                                            const std::vector<std::string>& explicit_refs) {
    std::set<std::string> refs(explicit_refs.begin(), explicit_refs.end());
    if (!refs.empty()) return refs;
    std::set<std::string> power_layers;
    for (const auto& l : pcb.layers) {
        if (l.kind == KiCadLayerKind::Power) power_layers.insert(l.canonical_name);
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        bool on_power = false;
        for (const auto& l : z.layers) {
            if (power_layers.count(l)) on_power = true;
        }
        if (on_power || is_common_reference_net_name(z.net_name)) refs.insert(z.net_name);
    }
    for (const auto& n : pcb.nets) {
        if (is_common_reference_net_name(n.name)) refs.insert(n.name);
    }
    return refs;
}

// ---------------------------------------------------------------------------
// Dense linear solver (Gaussian elimination with partial pivoting) for 2D MoM
// ---------------------------------------------------------------------------

bool solve_linear_system(std::vector<double> a, std::vector<double> b, std::size_t n,
                         std::vector<double>& x_out) {
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        double max_abs = std::abs(a[col * n + col]);
        for (std::size_t row = col + 1; row < n; ++row) {
            const double val = std::abs(a[row * n + col]);
            if (val > max_abs) {
                max_abs = val;
                pivot = row;
            }
        }
        if (max_abs < 1e-18 || !std::isfinite(max_abs)) return false;
        if (pivot != col) {
            for (std::size_t j = col; j < n; ++j) std::swap(a[col * n + j], a[pivot * n + j]);
            std::swap(b[col], b[pivot]);
        }
        const double inv_piv = 1.0 / a[col * n + col];
        for (std::size_t row = col + 1; row < n; ++row) {
            const double f = a[row * n + col] * inv_piv;
            if (f == 0.0) continue;
            for (std::size_t j = col + 1; j < n; ++j) a[row * n + j] -= f * a[col * n + j];
            b[row] -= f * b[col];
        }
    }
    x_out.assign(n, 0.0);
    for (std::size_t i = n; i-- > 0;) {
        double sum = b[i];
        for (std::size_t j = i + 1; j < n; ++j) sum -= a[i * n + j] * x_out[j];
        x_out[i] = sum / a[i * n + i];
        if (!std::isfinite(x_out[i])) return false;
    }
    return true;
}

struct MomPanel {
    double x = 0.0;
    double y = 0.0;
    double length = 0.0;
    int conductor = 0;
};

void append_trace_panels(double cx, double y_base, double w, double t, int cond, int n_seg,
                         std::vector<MomPanel>& out) {
    if (t <= 1e-6) {
        const double dw = w / static_cast<double>(n_seg);
        for (int i = 0; i < n_seg; ++i) {
            out.push_back({cx - 0.5 * w + (static_cast<double>(i) + 0.5) * dw, y_base, dw, cond});
        }
        return;
    }
    const int nt = std::clamp(static_cast<int>(std::lround(static_cast<double>(n_seg) * t / std::max(w, t))), 2, 4);
    const double dw = w / static_cast<double>(n_seg);
    const double dt = t / static_cast<double>(nt);
    for (int i = 0; i < n_seg; ++i) {
        const double x = cx - 0.5 * w + (static_cast<double>(i) + 0.5) * dw;
        out.push_back({x, y_base, dw, cond});
        out.push_back({x, y_base + t, dw, cond});
    }
    for (int i = 0; i < nt; ++i) {
        const double y = y_base + (static_cast<double>(i) + 0.5) * dt;
        out.push_back({cx - 0.5 * w, y, dt, cond});
        out.push_back({cx + 0.5 * w, y, dt, cond});
    }
}

bool solve_2x2_capacitance(const std::vector<double>& p_mat, const std::vector<MomPanel>& panels,
                           double c_out[2][2]) {
    const std::size_t m = panels.size();
    std::vector<double> v1(m, 0.0), v2(m, 0.0);
    for (std::size_t i = 0; i < m; ++i) {
        if (panels[i].conductor == 0) v1[i] = 1.0;
        else v2[i] = 1.0;
    }
    std::vector<double> q1, q2;
    if (!solve_linear_system(p_mat, v1, m, q1)) return false;
    if (!solve_linear_system(p_mat, v2, m, q2)) return false;
    c_out[0][0] = c_out[0][1] = c_out[1][0] = c_out[1][1] = 0.0;
    for (std::size_t i = 0; i < m; ++i) {
        if (panels[i].conductor == 0) {
            c_out[0][0] += q1[i];
            c_out[0][1] += q2[i];
        } else {
            c_out[1][0] += q1[i];
            c_out[1][1] += q2[i];
        }
    }
    return c_out[0][0] > 0.0 && c_out[1][1] > 0.0;
}

bool compute_kb_from_c_and_c0(const double c_diel[2][2], const double c_air[2][2],
                              double& kc_out, double& kl_out, double& kb_out) {
    const double det0 = c_air[0][0] * c_air[1][1] - c_air[0][1] * c_air[1][0];
    if (det0 <= 1e-18 || !std::isfinite(det0)) return false;
    // L / (mu0 * eps0) = C_air^-1.
    const double l00 = c_air[1][1] / det0;
    const double l11 = c_air[0][0] / det0;
    const double l01 = -0.5 * (c_air[0][1] + c_air[1][0]) / det0;
    const double c01 = 0.5 * (c_diel[0][1] + c_diel[1][0]);
    if (l00 <= 0.0 || l11 <= 0.0) return false;
    kc_out = std::clamp(-c01 / std::sqrt(c_diel[0][0] * c_diel[1][1]), 0.0, 0.999);
    kl_out = std::clamp(l01 / std::sqrt(l00 * l11), 0.0, 0.999);
    kb_out = 0.25 * (kc_out + kl_out);
    return std::isfinite(kb_out);
}

// ---------------------------------------------------------------------------
// Stackup layer spacing helpers
// ---------------------------------------------------------------------------

struct DielectricSpanInfo {
    bool ok = false;
    double thickness_um = 0.0;
    double er = 1.0;
    std::string reason;
};

// Sum dielectric and intervening copper thicknesses between copper_layers[ia] and copper_layers[ib].
DielectricSpanInfo stackup_span_between(const KiCadStackup& stackup,
                                        const std::vector<std::string>& cu_layers,
                                        std::size_t ia, std::size_t ib) {
    DielectricSpanInfo out;
    if (ia == ib || ia >= cu_layers.size() || ib >= cu_layers.size()) {
        out.reason = "invalid layer pair for stackup lookup";
        return out;
    }
    if (ia > ib) std::swap(ia, ib);
    double h_diel_sum = 0.0;
    double h_over_er = 0.0;
    double h_cu_intervening = 0.0;
    for (std::size_t k = ia; k < ib; ++k) {
        const auto dies = stackup.dielectrics_between(cu_layers[k], cu_layers[k + 1]);
        if (dies.empty()) {
            out.reason = "no dielectric layer in stackup between '" + cu_layers[k] + "' and '" +
                         cu_layers[k + 1] + "'";
            return out;
        }
        for (const auto* d : dies) {
            if (!d->thickness_um || !std::isfinite(*d->thickness_um) || *d->thickness_um <= 0.0) {
                out.reason = "dielectric '" + d->name + "' missing positive thickness";
                return out;
            }
            if (!d->epsilon_r || !std::isfinite(*d->epsilon_r) || *d->epsilon_r < 1.0) {
                out.reason = "dielectric '" + d->name + "' missing valid epsilon_r";
                return out;
            }
            h_diel_sum += *d->thickness_um;
            h_over_er += (*d->thickness_um) / (*d->epsilon_r);
        }
        if (k + 1 < ib) {
            const auto* cu = stackup.find_copper(cu_layers[k + 1]);
            if (cu && cu->thickness_um && *cu->thickness_um > 0.0) {
                h_cu_intervening += *cu->thickness_um;
            }
        }
    }
    if (h_diel_sum <= kEpsUm || h_over_er <= 0.0) {
        out.reason = "zero dielectric thickness between '" + cu_layers[ia] + "' and '" + cu_layers[ib] + "'";
        return out;
    }
    out.ok = true;
    out.thickness_um = h_diel_sum + h_cu_intervening;
    out.er = h_diel_sum / h_over_er;
    return out;
}

// ---------------------------------------------------------------------------
// Arc subdivision and 2D segment representation
// ---------------------------------------------------------------------------

struct TrackSeg {
    std::string net;
    std::string layer;
    std::size_t layer_idx = 0;
    Vec2 a;
    Vec2 b;
    Vec2 tangent;
    Vec2 normal;
    double length_um = 0.0;
    double width_um = 0.0;
    Box bbox;
};

void append_arc_chords_fine(const KiCadArc& arc, std::size_t layer_idx, std::vector<TrackSeg>& out) {
    const double arc_len = arc.length_um();
    if (arc_len <= 1e-3 || arc.net_name.empty()) return;
    std::vector<KiCadSegment> chords = arc.chords(false);
    // Ensure consecutive chord step angle <= kMaxArcChordAngleDeg so concentric arcs match smoothly.
    std::size_t n = std::max<std::size_t>(2, chords.size());
    const double min_cos = std::cos(kMaxArcChordAngleDeg * (kPi / 180.0));
    auto max_step_ok = [&](const std::vector<KiCadSegment>& cs) {
        if (cs.size() < 2) return true;
        for (std::size_t i = 0; i + 1 < cs.size(); ++i) {
            const Vec2 d0 = cs[i].end_um - cs[i].start_um;
            const Vec2 d1 = cs[i + 1].end_um - cs[i + 1].start_um;
            const double l0 = norm(d0);
            const double l1 = norm(d1);
            if (l0 <= kEpsUm || l1 <= kEpsUm) continue;
            if (dot(d0, d1) / (l0 * l1) < min_cos) return false;
        }
        return true;
    };
    while (!max_step_ok(chords) && n < 256) {
        n *= 2;
        chords.clear();
        chords.reserve(n);
        Vec2 prev = arc.point_at(0.0);
        for (std::size_t i = 1; i <= n; ++i) {
            const Vec2 cur = arc.point_at(static_cast<double>(i) / static_cast<double>(n));
            KiCadSegment s;
            s.start_um = prev;
            s.end_um = cur;
            s.width_um = arc.width_um;
            s.layer = arc.layer;
            s.net_name = arc.net_name;
            chords.push_back(s);
            prev = cur;
        }
    }
    for (const auto& c : chords) {
        const Vec2 d = c.end_um - c.start_um;
        const double len = norm(d);
        if (len <= 1e-3) continue;
        TrackSeg ts;
        ts.net = arc.net_name;
        ts.layer = arc.layer;
        ts.layer_idx = layer_idx;
        ts.a = c.start_um;
        ts.b = c.end_um;
        ts.tangent = d * (1.0 / len);
        ts.normal = {-ts.tangent.y, ts.tangent.x};
        ts.length_um = len;
        ts.width_um = c.width_um;
        const double r = 0.5 * c.width_um;
        ts.bbox = {std::min(ts.a.x, ts.b.x) - r, std::min(ts.a.y, ts.b.y) - r,
                   std::max(ts.a.x, ts.b.x) + r, std::max(ts.a.y, ts.b.y) + r};
        out.push_back(std::move(ts));
    }
}

// ---------------------------------------------------------------------------
// Polygon edge crossing & plane shielding along a segment interval
// ---------------------------------------------------------------------------

bool segment_crossing_t(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double& t_out) {
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) < 1e-12) return false;
    const Vec2 qp = c - a;
    const double t = cross(qp, s) / denom;
    const double u = cross(qp, r) / denom;
    if (t > 1e-7 && t < 1.0 - 1e-7 && u >= -1e-7 && u <= 1.0 + 1e-7) {
        t_out = t;
        return true;
    }
    return false;
}

bool point_in_poly_fast(Vec2 p, const KiCadFilledPolygon& poly) {
    if (poly.pts_um.size() < 3) return false;
    if (p.x < poly.bbox_um.x0 - kEpsUm || p.x > poly.bbox_um.x1 + kEpsUm ||
        p.y < poly.bbox_um.y0 - kEpsUm || p.y > poly.bbox_um.y1 + kEpsUm) {
        return false;
    }
    return point_in_polygon(p, poly.pts_um);
}

// Split segment [p0, p1] into exact sub-intervals classified by whether ANY intervening layer
// in `plane_layers` has filled reference-plane copper covering that sub-interval.
struct ShieldSubInterval {
    double t0 = 0.0;
    double t1 = 1.0;
    bool shielded = false;
    std::string plane_layer;
};

std::vector<ShieldSubInterval> classify_plane_shielding(
    Vec2 p0, Vec2 p1, const std::vector<std::string>& intervening_layers,
    const std::map<std::string, std::vector<const KiCadFilledPolygon*>>& ref_polys_by_layer) {
    if (intervening_layers.empty()) return {{0.0, 1.0, false, {}}};

    const Box seg_box{std::min(p0.x, p1.x), std::min(p0.y, p1.y),
                      std::max(p0.x, p1.x), std::max(p0.y, p1.y)};
    std::vector<double> cuts = {0.0, 1.0};
    bool any_candidate_poly = false;

    for (const auto& layer : intervening_layers) {
        const auto it = ref_polys_by_layer.find(layer);
        if (it == ref_polys_by_layer.end()) continue;
        for (const auto* poly : it->second) {
            if (poly->pts_um.size() < 3) continue;
            if (seg_box.x1 < poly->bbox_um.x0 - kEpsUm || seg_box.x0 > poly->bbox_um.x1 + kEpsUm ||
                seg_box.y1 < poly->bbox_um.y0 - kEpsUm || seg_box.y0 > poly->bbox_um.y1 + kEpsUm) {
                continue;
            }
            any_candidate_poly = true;
            const std::size_t n = poly->pts_um.size();
            for (std::size_t e = 0; e < n; ++e) {
                double t = 0.0;
                if (segment_crossing_t(p0, p1, poly->pts_um[e], poly->pts_um[(e + 1) % n], t)) {
                    cuts.push_back(t);
                }
            }
        }
    }

    if (!any_candidate_poly) return {{0.0, 1.0, false, {}}};

    std::sort(cuts.begin(), cuts.end());
    std::vector<double> uniq;
    for (double t : cuts) {
        if (uniq.empty() || t - uniq.back() > 1e-7) uniq.push_back(t);
    }

    std::vector<ShieldSubInterval> out;
    for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
        const double t0 = uniq[k];
        const double t1 = uniq[k + 1];
        if (t1 - t0 <= 1e-7) continue;
        const Vec2 mid = p0 + (p1 - p0) * (0.5 * (t0 + t1));
        bool shielded = false;
        std::string plane_layer;
        for (const auto& layer : intervening_layers) {
            const auto it = ref_polys_by_layer.find(layer);
            if (it == ref_polys_by_layer.end()) continue;
            for (const auto* poly : it->second) {
                if (point_in_poly_fast(mid, *poly)) {
                    shielded = true;
                    plane_layer = layer;
                    break;
                }
            }
            if (shielded) break;
        }
        if (!out.empty() && out.back().shielded == shielded && out.back().plane_layer == plane_layer) {
            out.back().t1 = t1;
        } else {
            out.push_back({t0, t1, shielded, std::move(plane_layer)});
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// 2D uniform spatial hash grid per copper layer
// ---------------------------------------------------------------------------

struct LayerGrid {
    double x0 = 0.0;
    double y0 = 0.0;
    double cell_um = 2000.0;
    int nx = 1;
    int ny = 1;
    std::vector<std::size_t> seg_indices;
    std::vector<std::vector<std::size_t>> cells;

    void build(const std::vector<TrackSeg>& segs, const std::vector<std::size_t>& indices, double desired_cell_um) {
        seg_indices = indices;
        if (indices.empty()) return;
        Box b = segs[indices[0]].bbox;
        for (std::size_t idx : indices) {
            b.x0 = std::min(b.x0, segs[idx].bbox.x0);
            b.y0 = std::min(b.y0, segs[idx].bbox.y0);
            b.x1 = std::max(b.x1, segs[idx].bbox.x1);
            b.y1 = std::max(b.y1, segs[idx].bbox.y1);
        }
        x0 = b.x0;
        y0 = b.y0;
        cell_um = std::max(500.0, desired_cell_um);
        const double w = std::max(1.0, b.x1 - b.x0);
        const double h = std::max(1.0, b.y1 - b.y0);
        while (true) {
            const long long cx = static_cast<long long>(std::floor(w / cell_um)) + 1;
            const long long cy = static_cast<long long>(std::floor(h / cell_um)) + 1;
            if (cx * cy <= 2000000LL) {
                nx = static_cast<int>(cx);
                ny = static_cast<int>(cy);
                break;
            }
            cell_um *= 2.0;
        }
        cells.assign(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny), {});
        for (std::size_t idx : indices) {
            const Box& sb = segs[idx].bbox;
            const int ix0 = std::clamp(static_cast<int>(std::floor((sb.x0 - x0) / cell_um)), 0, nx - 1);
            const int iy0 = std::clamp(static_cast<int>(std::floor((sb.y0 - y0) / cell_um)), 0, ny - 1);
            const int ix1 = std::clamp(static_cast<int>(std::floor((sb.x1 - x0) / cell_um)), 0, nx - 1);
            const int iy1 = std::clamp(static_cast<int>(std::floor((sb.y1 - y0) / cell_um)), 0, ny - 1);
            for (int iy = iy0; iy <= iy1; ++iy) {
                for (int ix = ix0; ix <= ix1; ++ix) {
                    cells[static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(ix)]
                        .push_back(idx);
                }
            }
        }
    }

    void query(const Box& qbox, double margin_um, std::vector<std::size_t>& out) const {
        out.clear();
        if (cells.empty()) return;
        const int ix0 = std::clamp(static_cast<int>(std::floor((qbox.x0 - margin_um - x0) / cell_um)), 0, nx - 1);
        const int iy0 = std::clamp(static_cast<int>(std::floor((qbox.y0 - margin_um - y0) / cell_um)), 0, ny - 1);
        const int ix1 = std::clamp(static_cast<int>(std::floor((qbox.x1 + margin_um - x0) / cell_um)), 0, nx - 1);
        const int iy1 = std::clamp(static_cast<int>(std::floor((qbox.y1 + margin_um - y0) / cell_um)), 0, ny - 1);
        for (int iy = iy0; iy <= iy1; ++iy) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                const auto& bucket =
                    cells[static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(ix)];
                out.insert(out.end(), bucket.begin(), bucket.end());
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
};

// ---------------------------------------------------------------------------
// Coupling cache & stackup topology resolver
// ---------------------------------------------------------------------------

struct CouplingCacheKey {
    int topo = 0;
    long long wa = 0;
    long long wb = 0;
    long long gap = 0;
    long long t = 0;
    long long h1 = 0;
    long long er1 = 0;
    long long h2 = 0;
    long long er2 = 0;
    long long h_sep = 0;
    long long er_sep = 0;

    bool operator<(const CouplingCacheKey& o) const {
        return std::tie(topo, wa, wb, gap, t, h1, er1, h2, er2, h_sep, er_sep) <
               std::tie(o.topo, o.wa, o.wb, o.gap, o.t, o.h1, o.er1, o.h2, o.er2, o.h_sep, o.er_sep);
    }
};

struct LayerStackContext {
    bool stackup_present = false;
    std::string topology = "unknown";
    double copper_thickness_um = 0.0;
    double h1_um = 0.0;
    double er1 = 1.0;
    double h2_um = 0.0;
    double er2 = 1.0;
    double h_sep_um = 0.0;
    double er_sep = 1.0;
    std::optional<double> height_above_ref_um;
    std::optional<double> upper_ref_height_um;
    std::optional<double> vertical_gap_um;
    bool coupling_ready = false;
    std::string unavailable_reason;
};

LayerStackContext resolve_same_layer_stack(
    const KiCadPcb& pcb, const std::vector<std::string>& cu_layers, std::size_t layer_idx,
    const std::vector<bool>& layer_has_ref_plane) {
    LayerStackContext ctx;
    ctx.stackup_present = pcb.stackup.has_stackup;
    if (!pcb.stackup.has_stackup) {
        ctx.unavailable_reason = "board stackup section is missing";
        return ctx;
    }
    const auto* cu = pcb.stackup.find_copper(cu_layers[layer_idx]);
    if (!cu || !cu->thickness_um || *cu->thickness_um <= 0.0) {
        ctx.unavailable_reason = "copper thickness missing in stackup for layer '" + cu_layers[layer_idx] + "'";
        return ctx;
    }
    ctx.copper_thickness_um = *cu->thickness_um;

    std::optional<std::size_t> ref_above;
    for (std::size_t k = layer_idx; k-- > 0;) {
        if (layer_has_ref_plane[k]) {
            ref_above = k;
            break;
        }
    }
    std::optional<std::size_t> ref_below;
    for (std::size_t k = layer_idx + 1; k < cu_layers.size(); ++k) {
        if (layer_has_ref_plane[k]) {
            ref_below = k;
            break;
        }
    }
    if (!ref_above && !ref_below) {
        ctx.unavailable_reason = "no reference plane copper detected for layer '" + cu_layers[layer_idx] + "'";
        return ctx;
    }
    if (ref_above && ref_below) {
        const auto s1 = stackup_span_between(pcb.stackup, cu_layers, *ref_above, layer_idx);
        const auto s2 = stackup_span_between(pcb.stackup, cu_layers, layer_idx, *ref_below);
        if (!s1.ok) {
            ctx.unavailable_reason = s1.reason;
            return ctx;
        }
        if (!s2.ok) {
            ctx.unavailable_reason = s2.reason;
            return ctx;
        }
        ctx.topology = "stripline";
        ctx.h1_um = s1.thickness_um;
        ctx.er1 = s1.er;
        ctx.h2_um = s2.thickness_um;
        ctx.er2 = s2.er;
        ctx.height_above_ref_um = std::min(s1.thickness_um, s2.thickness_um);
        ctx.upper_ref_height_um = std::max(s1.thickness_um, s2.thickness_um);
        ctx.coupling_ready = true;
        return ctx;
    }
    const std::size_t ref_idx = ref_above ? *ref_above : *ref_below;
    const auto s1 = stackup_span_between(pcb.stackup, cu_layers, layer_idx, ref_idx);
    if (!s1.ok) {
        ctx.unavailable_reason = s1.reason;
        return ctx;
    }
    ctx.topology = "microstrip";
    ctx.h1_um = s1.thickness_um;
    ctx.er1 = s1.er;
    ctx.height_above_ref_um = s1.thickness_um;
    ctx.coupling_ready = true;
    return ctx;
}

LayerStackContext resolve_adjacent_layer_stack(
    const KiCadPcb& pcb, const std::vector<std::string>& cu_layers,
    std::size_t idx_top, std::size_t idx_bot, const std::vector<bool>& layer_has_ref_plane) {
    LayerStackContext ctx;
    ctx.stackup_present = pcb.stackup.has_stackup;
    if (!pcb.stackup.has_stackup) {
        ctx.unavailable_reason = "board stackup section is missing";
        return ctx;
    }
    const auto sep = stackup_span_between(pcb.stackup, cu_layers, idx_top, idx_bot);
    if (!sep.ok) {
        ctx.unavailable_reason = sep.reason;
        return ctx;
    }
    ctx.h_sep_um = sep.thickness_um;
    ctx.er_sep = sep.er;
    ctx.vertical_gap_um = sep.thickness_um;

    const auto* cu_top = pcb.stackup.find_copper(cu_layers[idx_top]);
    const auto* cu_bot = pcb.stackup.find_copper(cu_layers[idx_bot]);
    if (!cu_top || !cu_top->thickness_um || *cu_top->thickness_um <= 0.0 ||
        !cu_bot || !cu_bot->thickness_um || *cu_bot->thickness_um <= 0.0) {
        ctx.unavailable_reason = "copper thickness missing in stackup for adjacent layers '" +
                                 cu_layers[idx_top] + "' and '" + cu_layers[idx_bot] + "'";
        return ctx;
    }
    ctx.copper_thickness_um = 0.5 * (*cu_top->thickness_um + *cu_bot->thickness_um);

    std::optional<std::size_t> ref_above;
    for (std::size_t k = idx_top; k-- > 0;) {
        if (layer_has_ref_plane[k]) {
            ref_above = k;
            break;
        }
    }
    std::optional<std::size_t> ref_below;
    for (std::size_t k = idx_bot + 1; k < cu_layers.size(); ++k) {
        if (layer_has_ref_plane[k]) {
            ref_below = k;
            break;
        }
    }
    if (!ref_above && !ref_below) {
        ctx.unavailable_reason = "no reference plane layer for adjacent-layer overlap between '" +
                                 cu_layers[idx_top] + "' and '" + cu_layers[idx_bot] + "'";
        return ctx;
    }
    if (ref_above && ref_below) {
        const auto s1 = stackup_span_between(pcb.stackup, cu_layers, *ref_above, idx_top);
        const auto s2 = stackup_span_between(pcb.stackup, cu_layers, idx_bot, *ref_below);
        if (!s1.ok) {
            ctx.unavailable_reason = s1.reason;
            return ctx;
        }
        if (!s2.ok) {
            ctx.unavailable_reason = s2.reason;
            return ctx;
        }
        ctx.topology = "broadside_stripline";
        ctx.h1_um = s1.thickness_um;
        ctx.er1 = s1.er;
        ctx.h2_um = s2.thickness_um;
        ctx.er2 = s2.er;
        ctx.height_above_ref_um = std::min(s1.thickness_um, s2.thickness_um);
        ctx.upper_ref_height_um = std::max(s1.thickness_um, s2.thickness_um);
        ctx.coupling_ready = true;
        return ctx;
    }
    // One reference plane outside the adjacent pair: inner signal is closer to the plane.
    const bool plane_below = ref_below.has_value();
    const auto s_ref = plane_below
                           ? stackup_span_between(pcb.stackup, cu_layers, idx_bot, *ref_below)
                           : stackup_span_between(pcb.stackup, cu_layers, *ref_above, idx_top);
    if (!s_ref.ok) {
        ctx.unavailable_reason = s_ref.reason;
        return ctx;
    }
    ctx.topology = "broadside_microstrip";
    ctx.h1_um = s_ref.thickness_um;
    ctx.er1 = s_ref.er;
    ctx.height_above_ref_um = s_ref.thickness_um;
    ctx.coupling_ready = true;
    return ctx;
}

// ---------------------------------------------------------------------------
// Elementary parallel piece accumulation (subdivision-invariant)
// ---------------------------------------------------------------------------

struct ParallelPiece {
    double length_um = 0.0;  // Already symmetrized (0.5 * interval length from one direction).
    double gap_um = 0.0;     // Edge-to-edge gap (same-layer) or vertical/XY gap (adjacent-layer).
    double xy_gap_um = 0.0;
    double width_a_um = 0.0;
    double width_b_um = 0.0;
    Vec2 p0;
    Vec2 p1;
};

struct LayerAccumKey {
    std::size_t layer_a_idx = 0;
    std::size_t layer_b_idx = 0;
    bool plane_between = false;
    std::string intervening_plane_layer;

    bool operator<(const LayerAccumKey& o) const {
        return std::tie(layer_a_idx, layer_b_idx, plane_between, intervening_plane_layer) <
               std::tie(o.layer_a_idx, o.layer_b_idx, o.plane_between, o.intervening_plane_layer);
    }
};

struct LayerAccum {
    std::vector<ParallelPiece> pieces;
};

bool parse_double_strict(std::string_view text, double& out) {
    if (text.empty()) return false;
    std::string s(text);
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(out);
}

}  // namespace

// ---------------------------------------------------------------------------
// CLI parser: `--max-parallel CLASS:GAP1=LEN1[,GAP2=LEN2[,...]]` (up to 4)
// ---------------------------------------------------------------------------

bool parse_max_parallel_spec(std::string_view spec, NetClassParallelRule& out, std::string& error) {
    out = NetClassParallelRule{};
    error.clear();
    const std::size_t colon = spec.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= spec.size()) {
        error = "expected CLASS:GAP1=LEN1[,GAP2=LEN2...] in mm (up to 4 pairs)";
        return false;
    }
    out.net_class = std::string(spec.substr(0, colon));
    std::string_view rest = spec.substr(colon + 1);
    while (!rest.empty()) {
        const std::size_t comma = rest.find(',');
        const std::string_view item = (comma == std::string_view::npos) ? rest : rest.substr(0, comma);
        const std::size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 >= item.size()) {
            error = "invalid GAP=LEN entry '" + std::string(item) + "' (expected millimetre values)";
            return false;
        }
        double gap_mm = 0.0;
        double len_mm = 0.0;
        if (!parse_double_strict(item.substr(0, eq), gap_mm) || gap_mm < 0.0) {
            error = "parallel gap must be a non-negative finite number in mm: '" + std::string(item.substr(0, eq)) + "'";
            return false;
        }
        if (!parse_double_strict(item.substr(eq + 1), len_mm) || len_mm <= 0.0) {
            error = "parallel length limit must be a positive finite number in mm: '" +
                    std::string(item.substr(eq + 1)) + "'";
            return false;
        }
        out.limits.push_back({gap_mm * 1000.0, len_mm * 1000.0});
        if (out.limits.size() > kMaxParallelGapPairs) {
            error = "at most " + std::to_string(kMaxParallelGapPairs) +
                    " (gap, length) pairs are permitted per net class";
            return false;
        }
        if (comma == std::string_view::npos) break;
        rest = rest.substr(comma + 1);
        if (rest.empty()) {
            error = "trailing comma in --max-parallel specification";
            return false;
        }
    }
    if (out.limits.empty()) {
        error = "at least one GAP=LEN pair is required";
        return false;
    }
    std::sort(out.limits.begin(), out.limits.end(), [](const ParallelGapLimit& a, const ParallelGapLimit& b) {
        if (a.max_gap_um != b.max_gap_um) return a.max_gap_um < b.max_gap_um;
        return a.max_length_um < b.max_length_um;
    });
    return true;
}

// ---------------------------------------------------------------------------
// 2D quasi-TEM electrostatic Method-of-Moments backward coupling estimator
// ---------------------------------------------------------------------------

BackwardCouplingEstimate estimate_backward_coupling(
    std::string_view topology,
    double width_a_um,
    double width_b_um,
    double gap_um,
    double copper_thickness_um,
    double h1_um,
    double er1,
    double h2_um,
    double er2,
    double h_sep_um,
    double er_sep) {
    BackwardCouplingEstimate est;
    est.topology = std::string(topology);

    auto refuse = [&](std::string reason) {
        est.available = false;
        est.unavailable_reason = std::move(reason);
        return est;
    };

    if (!std::isfinite(width_a_um) || width_a_um <= 0.0 || !std::isfinite(width_b_um) || width_b_um <= 0.0) {
        return refuse("trace widths must be positive");
    }
    if (!std::isfinite(copper_thickness_um) || copper_thickness_um < 0.0) {
        return refuse("copper thickness must be non-negative");
    }
    if (!std::isfinite(h1_um) || h1_um <= 0.0) {
        return refuse("reference plane height h1 must be positive");
    }
    if (!std::isfinite(er1) || er1 < 1.0) {
        return refuse("dielectric epsilon_r must be >= 1.0");
    }

    constexpr int kPanelsPerFace = 8;

    if (topology == "microstrip") {
        if (!std::isfinite(gap_um) || gap_um <= kEpsUm) {
            return refuse("same-layer edge-to-edge gap must be positive");
        }
        std::vector<MomPanel> panels;
        const double cx1 = -0.5 * gap_um - 0.5 * width_a_um;
        const double cx2 = 0.5 * gap_um + 0.5 * width_b_um;
        append_trace_panels(cx1, h1_um, width_a_um, copper_thickness_um, 0, kPanelsPerFace, panels);
        append_trace_panels(cx2, h1_um, width_b_um, copper_thickness_um, 1, kPanelsPerFace, panels);
        const std::size_t m = panels.size();

        auto build_p = [&](double er_val) {
            const double kappa = (er_val - 1.0) / (er_val + 1.0);
            const int n_img = (std::abs(kappa) < 1e-9)
                                  ? 1
                                  : std::min(40, static_cast<int>(std::ceil(
                                                     std::log(1e-6) / std::log(std::max(std::abs(kappa), 1e-6)))) +
                                                     2);
            std::vector<double> p_mat(m * m, 0.0);
            for (std::size_t i = 0; i < m; ++i) {
                const auto& pi = panels[i];
                for (std::size_t j = 0; j < m; ++j) {
                    const auto& pj = panels[j];
                    const double dx = pi.x - pj.x;
                    double r_dir = 0.0;
                    double r_surf = 0.0;
                    if (i == j) {
                        r_dir = (0.5 * pi.length) / kEulerE;
                        r_surf = (std::abs(pi.y - h1_um) < 1e-9) ? r_dir : (2.0 * (pi.y - h1_um));
                    } else {
                        r_dir = std::hypot(dx, pi.y - pj.y);
                        r_surf = std::max(1e-9, std::hypot(dx, pi.y + pj.y - 2.0 * h1_um));
                    }
                    double val = -std::log(std::max(1e-9, r_dir));
                    if (std::abs(kappa) > 1e-12) {
                        val += kappa * std::log(std::max(1e-9, r_surf));
                        double kn = 1.0 - kappa * kappa;
                        for (int n = 1; n <= n_img; ++n) {
                            const double rn = std::hypot(dx, pi.y + pj.y + 2.0 * static_cast<double>(n - 1) * h1_um);
                            val += kn * std::log(std::max(1e-9, rn));
                            kn *= -kappa;
                        }
                    } else {
                        val += std::log(std::max(1e-9, std::hypot(dx, pi.y + pj.y)));
                    }
                    p_mat[i * m + j] = val / (2.0 * kPi);
                }
            }
            return p_mat;
        };

        double c_diel[2][2]{};
        double c_air[2][2]{};
        if (!solve_2x2_capacitance(build_p(er1), panels, c_diel) ||
            !solve_2x2_capacitance(build_p(1.0), panels, c_air) ||
            !compute_kb_from_c_and_c0(c_diel, c_air, est.kc, est.kl, est.kb)) {
            return refuse("2D microstrip electrostatic solve failed to converge");
        }
        est.available = true;
        return est;
    }

    if (topology == "stripline" || topology == "broadside_stripline") {
        if (!std::isfinite(h2_um) || h2_um <= 0.0) {
            return refuse("second reference plane height h2 must be positive for stripline");
        }
        if (!std::isfinite(er2) || er2 < 1.0) {
            return refuse("second dielectric epsilon_r must be >= 1.0 for stripline");
        }
        double b_tot = 0.0;
        double cx1 = 0.0, cx2 = 0.0, y1 = 0.0, y2 = 0.0;
        if (topology == "stripline") {
            if (!std::isfinite(gap_um) || gap_um <= kEpsUm) {
                return refuse("same-layer edge-to-edge gap must be positive");
            }
            b_tot = h1_um + copper_thickness_um + h2_um;
            cx1 = -0.5 * gap_um - 0.5 * width_a_um;
            cx2 = 0.5 * gap_um + 0.5 * width_b_um;
            y1 = h1_um;
            y2 = h1_um;
        } else {
            if (!std::isfinite(h_sep_um) || h_sep_um <= 0.0) {
                return refuse("vertical dielectric separation h_sep must be positive for broadside stripline");
            }
            if (!std::isfinite(er_sep) || er_sep < 1.0) {
                return refuse("inter-layer dielectric epsilon_r must be >= 1.0");
            }
            const double xy_gap = std::max(0.0, std::isfinite(gap_um) ? gap_um : 0.0);
            b_tot = h1_um + copper_thickness_um + h_sep_um + copper_thickness_um + h2_um;
            cx1 = 0.0;
            cx2 = xy_gap;
            y1 = h1_um;
            y2 = h1_um + copper_thickness_um + h_sep_um;
        }
        std::vector<MomPanel> panels;
        append_trace_panels(cx1, y1, width_a_um, copper_thickness_um, 0, kPanelsPerFace, panels);
        append_trace_panels(cx2, y2, width_b_um, copper_thickness_um, 1, kPanelsPerFace, panels);
        const std::size_t m = panels.size();
        const double inv_b = kPi / b_tot;
        std::vector<double> p_mat(m * m, 0.0);
        for (std::size_t i = 0; i < m; ++i) {
            const auto& pi = panels[i];
            for (std::size_t j = 0; j < m; ++j) {
                const auto& pj = panels[j];
                if (i == j) {
                    const double r_eff = (0.5 * pi.length) / kEulerE;
                    const double num = 0.5 * (inv_b * r_eff) * (inv_b * r_eff);
                    const double den = std::max(1e-30, 1.0 - std::cos(2.0 * inv_b * pi.y));
                    p_mat[i * m + j] = (-0.25 / kPi) * std::log(std::max(1e-30, num / den));
                } else {
                    const double dx = std::abs(pi.x - pj.x) * inv_b;
                    if (dx > 25.0) {
                        p_mat[i * m + j] = 0.0;
                    } else {
                        const double ch = std::cosh(dx);
                        const double num = std::max(1e-30, ch - std::cos((pi.y - pj.y) * inv_b));
                        const double den = std::max(1e-30, ch - std::cos((pi.y + pj.y) * inv_b));
                        p_mat[i * m + j] = (-0.25 / kPi) * std::log(num / den);
                    }
                }
            }
        }
        double c_air[2][2]{};
        if (!solve_2x2_capacitance(p_mat, panels, c_air)) {
            return refuse("2D stripline electrostatic solve failed to converge");
        }
        // Homogeneous parallel-plate dielectric gives kC = kL = k and Kb = 0.5 * k.
        if (!compute_kb_from_c_and_c0(c_air, c_air, est.kc, est.kl, est.kb)) {
            return refuse("2D stripline coupling extraction failed");
        }
        est.available = true;
        return est;
    }

    if (topology == "broadside_microstrip") {
        if (!std::isfinite(h_sep_um) || h_sep_um <= 0.0) {
            return refuse("vertical dielectric separation h_sep must be positive for broadside microstrip");
        }
        const double er_eff_sub = (std::isfinite(er_sep) && er_sep >= 1.0)
                                      ? ((h1_um + h_sep_um) / (h1_um / er1 + h_sep_um / er_sep))
                                      : er1;
        const double h_total = h1_um + copper_thickness_um + h_sep_um;
        const double xy_gap = std::max(0.0, std::isfinite(gap_um) ? gap_um : 0.0);
        std::vector<MomPanel> panels;
        // Conductor 0 on surface at y = h_total; Conductor 1 buried at y = h1_um.
        append_trace_panels(0.0, h_total, width_a_um, copper_thickness_um, 0, kPanelsPerFace, panels);
        append_trace_panels(xy_gap, h1_um, width_b_um, copper_thickness_um, 1, kPanelsPerFace, panels);
        const std::size_t m = panels.size();

        auto build_p = [&](double er_val) {
            const double kappa = (er_val - 1.0) / (er_val + 1.0);
            const int n_img = (std::abs(kappa) < 1e-9)
                                  ? 1
                                  : std::min(40, static_cast<int>(std::ceil(
                                                     std::log(1e-6) / std::log(std::max(std::abs(kappa), 1e-6)))) +
                                                     2);
            std::vector<double> p_mat(m * m, 0.0);
            for (std::size_t i = 0; i < m; ++i) {
                const auto& pi = panels[i];
                for (std::size_t j = 0; j < m; ++j) {
                    const auto& pj = panels[j];
                    const double dx = pi.x - pj.x;
                    if (std::abs(kappa) < 1e-12) {
                        const double r_dir = (i == j) ? ((0.5 * pi.length) / kEulerE) : std::hypot(dx, pi.y - pj.y);
                        const double r_gnd = std::hypot(dx, pi.y + pj.y);
                        p_mat[i * m + j] = (-std::log(std::max(1e-9, r_dir)) + std::log(std::max(1e-9, r_gnd))) /
                                           (2.0 * kPi);
                    } else if (pi.conductor == 0 && pj.conductor == 0) {
                        double r_dir = 0.0;
                        double r_surf = 0.0;
                        if (i == j) {
                            r_dir = (0.5 * pi.length) / kEulerE;
                            r_surf = (std::abs(pi.y - h_total) < 1e-9) ? r_dir : (2.0 * (pi.y - h_total));
                        } else {
                            r_dir = std::hypot(dx, pi.y - pj.y);
                            r_surf = std::max(1e-9, std::hypot(dx, pi.y + pj.y - 2.0 * h_total));
                        }
                        double val = -std::log(std::max(1e-9, r_dir)) + kappa * std::log(std::max(1e-9, r_surf));
                        double kn = 1.0 - kappa * kappa;
                        for (int n = 1; n <= n_img; ++n) {
                            val += kn * std::log(std::max(
                                            1e-9, std::hypot(dx, pi.y + pj.y + 2.0 * static_cast<double>(n - 1) * h_total)));
                            kn *= -kappa;
                        }
                        p_mat[i * m + j] = val / (2.0 * kPi);
                    } else if (pi.conductor == 1 && pj.conductor == 1) {
                        double val = 0.0;
                        double kn = 1.0;
                        for (int n = 0; n <= n_img; ++n) {
                            const double r1 = (i == j && n == 0)
                                                  ? ((0.5 * pi.length) / kEulerE)
                                                  : std::hypot(dx, std::abs(pi.y - pj.y) + 2.0 * static_cast<double>(n) * h_total);
                            const double r2 = std::hypot(dx, pi.y + pj.y + 2.0 * static_cast<double>(n) * h_total);
                            const double r3 =
                                std::max(1e-9, std::hypot(dx, 2.0 * static_cast<double>(n + 1) * h_total - (pi.y + pj.y)));
                            const double r4 = std::max(
                                1e-9, std::hypot(dx, 2.0 * static_cast<double>(n + 1) * h_total - std::abs(pi.y - pj.y)));
                            val += kn * (-std::log(std::max(1e-9, r1)) + std::log(std::max(1e-9, r2)) -
                                         kappa * std::log(r3) + kappa * std::log(r4));
                            kn *= -kappa;
                        }
                        p_mat[i * m + j] = val / (2.0 * kPi * er_val);
                    } else {
                        const double ya = (pi.conductor == 0) ? pi.y : pj.y;
                        const double yd = (pi.conductor == 0) ? pj.y : pi.y;
                        double val = 0.0;
                        double kn = 1.0;
                        for (int n = 0; n <= n_img; ++n) {
                            const double r1 =
                                std::max(1e-9, std::hypot(dx, (ya - yd) + 2.0 * static_cast<double>(n) * h_total));
                            const double r2 = std::hypot(dx, (ya + yd) + 2.0 * static_cast<double>(n) * h_total);
                            val += kn * (-std::log(r1) + std::log(std::max(1e-9, r2)));
                            kn *= -kappa;
                        }
                        p_mat[i * m + j] = val / (kPi * (er_val + 1.0));
                    }
                }
            }
            return p_mat;
        };

        double c_diel[2][2]{};
        double c_air[2][2]{};
        if (!solve_2x2_capacitance(build_p(er_eff_sub), panels, c_diel) ||
            !solve_2x2_capacitance(build_p(1.0), panels, c_air) ||
            !compute_kb_from_c_and_c0(c_diel, c_air, est.kc, est.kl, est.kb)) {
            return refuse("2D broadside microstrip electrostatic solve failed to converge");
        }
        est.available = true;
        return est;
    }

    return refuse("unsupported coupling topology '" + std::string(topology) + "'");
}

// ---------------------------------------------------------------------------
// Main read-only parallel-run audit
// ---------------------------------------------------------------------------

ParallelRunReport audit_parallel_runs(const KiCadPcb& pcb,
                                      const KiCadDesignRules* rules,
                                      const ParallelRunAuditOptions& options) {
    ParallelRunReport report;
    report.has_limits = options.spec.has_limits();
    report.stackup_available = pcb.stackup.has_stackup;
    const bool coupling_without_stackup = options.spec.max_backward_coupling.has_value() && !report.stackup_available;
    report.status = !report.has_limits ? "list_only" : (coupling_without_stackup ? "unassessed" : "pass");
    report.coupling_formula =
        "Kb = 0.25 * (kC + kL), from 2D quasi-TEM electrostatic Method of Moments "
        "(dielectric-slab image series for microstrip; parallel-plate conformal Green's function "
        "for stripline and broadside dual-stripline)";
    report.coupling_limits = {
        "Saturated near-end crosstalk upper bound (assumes parallel length >= v * tr / 2 and matched Z0 terminations).",
        "Assumes lossless quasi-TEM propagation, infinite reference plane(s) and no solder-mask or neighbor shielding.",
        "Without a complete stackup and reference plane, Kb is omitted and a coupling limit never receives a pass.",
    };

    const std::vector<std::string> cu_layers = pcb.copper_layer_names();
    if (cu_layers.empty()) return report;

    std::map<std::string, std::size_t> layer_to_idx;
    for (std::size_t i = 0; i < cu_layers.size(); ++i) layer_to_idx[cu_layers[i]] = i;

    // 1. Collect reference planes (filled polygons of reference nets per copper layer).
    const std::set<std::string> ref_nets = detect_reference_nets(pcb, options.reference_nets);
    std::map<std::string, std::vector<const KiCadFilledPolygon*>> ref_polys_by_layer;
    std::vector<bool> layer_has_ref_plane(cu_layers.size(), false);
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty() || !ref_nets.count(z.net_name)) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            const auto it = layer_to_idx.find(fp.layer);
            if (it == layer_to_idx.end()) continue;
            ref_polys_by_layer[fp.layer].push_back(&fp);
            layer_has_ref_plane[it->second] = true;
        }
    }

    // 2. Collect all routed tracks and fine arc chords.
    std::vector<TrackSeg> segs;
    segs.reserve(pcb.segments.size() + pcb.arcs.size() * 8);
    std::vector<std::vector<std::size_t>> segs_by_layer(cu_layers.size());
    for (const auto& s : pcb.segments) {
        if (s.net_name.empty()) continue;
        const auto it = layer_to_idx.find(s.layer);
        if (it == layer_to_idx.end()) continue;
        const Vec2 d = s.end_um - s.start_um;
        const double len = norm(d);
        if (len <= 1e-3) continue;
        TrackSeg ts;
        ts.net = s.net_name;
        ts.layer = s.layer;
        ts.layer_idx = it->second;
        ts.a = s.start_um;
        ts.b = s.end_um;
        ts.tangent = d * (1.0 / len);
        ts.normal = {-ts.tangent.y, ts.tangent.x};
        ts.length_um = len;
        ts.width_um = s.width_um;
        const double r = 0.5 * s.width_um;
        ts.bbox = {std::min(ts.a.x, ts.b.x) - r, std::min(ts.a.y, ts.b.y) - r,
                   std::max(ts.a.x, ts.b.x) + r, std::max(ts.a.y, ts.b.y) + r};
        segs_by_layer[it->second].push_back(segs.size());
        segs.push_back(std::move(ts));
    }
    for (const auto& a : pcb.arcs) {
        if (a.net_name.empty()) continue;
        const auto it = layer_to_idx.find(a.layer);
        if (it == layer_to_idx.end()) continue;
        const std::size_t start_idx = segs.size();
        // Calculate the same chord endpoints even if a save reverses the arc.
        if (options.geometry_only && std::tie(a.start_um.x, a.start_um.y) > std::tie(a.end_um.x, a.end_um.y)) {
            auto reversed = a;
            std::swap(reversed.start_um, reversed.end_um);
            append_arc_chords_fine(reversed, it->second, segs);
        } else {
            append_arc_chords_fine(a, it->second, segs);
        }
        for (std::size_t k = start_idx; k < segs.size(); ++k) segs_by_layer[it->second].push_back(k);
    }

    if (segs.empty()) return report;
    // Draft and saved snapshots may enumerate copper in different orders.
    // Canonicalize the sweep before summation and witness tie-breaking.
    if (options.geometry_only) {
        // A save can reverse a trace. Keep the witness at the same end of the overlap.
        for (auto& s : segs) {
            if (std::tie(s.a.x, s.a.y) > std::tie(s.b.x, s.b.y)) {
                std::swap(s.a, s.b);
                s.tangent = s.tangent * -1.0;
                s.normal = s.normal * -1.0;
            }
        }
        std::ranges::sort(segs, [](const TrackSeg& a, const TrackSeg& b) {
            return std::tie(a.net, a.layer, a.a.x, a.a.y, a.b.x, a.b.y, a.width_um) <
                   std::tie(b.net, b.layer, b.a.x, b.a.y, b.b.x, b.b.y, b.width_um);
        });
        for (auto& indices : segs_by_layer) indices.clear();
        for (std::size_t i = 0; i < segs.size(); ++i) segs_by_layer[segs[i].layer_idx].push_back(i);
    }

    // 3. Determine scan thresholds so every declared rule limit is fully covered.
    double scan_same_gap_um = options.same_layer_max_gap_um.value_or(kDefaultScanMaxGapUm);
    double min_report_len_um = options.min_reported_length_um;
    if (options.spec.max_gap_mm) {
        scan_same_gap_um = std::max(scan_same_gap_um, (*options.spec.max_gap_mm) * 1000.0);
    }
    if (options.spec.max_length_mm) {
        min_report_len_um = std::min(min_report_len_um, 0.5 * (*options.spec.max_length_mm) * 1000.0);
    }
    for (const auto& cr : options.spec.class_rules) {
        for (const auto& lim : cr.limits) {
            scan_same_gap_um = std::max(scan_same_gap_um, lim.max_gap_um);
            min_report_len_um = std::min(min_report_len_um, 0.5 * lim.max_length_um);
        }
    }
    const double scan_adj_xy_gap_um = std::max(0.0, options.adjacent_layer_max_xy_gap_um);
    const double cos_ang_tol = std::cos(std::clamp(options.angle_tolerance_deg, 0.1, 45.0) * (kPi / 180.0));

    // 4. Identify adjacent signal-bearing copper layers (no other signal-bearing layer between them).
    std::vector<std::size_t> active_sig_layers;
    for (std::size_t i = 0; i < cu_layers.size(); ++i) {
        if (!segs_by_layer[i].empty()) active_sig_layers.push_back(i);
    }
    std::vector<std::vector<std::size_t>> adjacent_targets(cu_layers.size());
    for (std::size_t k = 0; k + 1 < active_sig_layers.size(); ++k) {
        const std::size_t la = active_sig_layers[k];
        const std::size_t lb = active_sig_layers[k + 1];
        adjacent_targets[la].push_back(lb);
        adjacent_targets[lb].push_back(la);
    }

    // Build spatial grids per layer.
    std::vector<LayerGrid> grids(cu_layers.size());
    const double grid_cell_um = std::max(2000.0, scan_same_gap_um);
    for (std::size_t i = 0; i < cu_layers.size(); ++i) {
        grids[i].build(segs, segs_by_layer[i], grid_cell_um);
    }

    // Precompute stackup contexts for same-layer and adjacent-layer pairs.
    std::vector<LayerStackContext> same_stack(cu_layers.size());
    for (std::size_t i = 0; i < cu_layers.size(); ++i) {
        same_stack[i] = resolve_same_layer_stack(pcb, cu_layers, i, layer_has_ref_plane);
    }
    std::map<std::pair<std::size_t, std::size_t>, LayerStackContext> adj_stack;
    for (std::size_t k = 0; k + 1 < active_sig_layers.size(); ++k) {
        const std::size_t la = active_sig_layers[k];
        const std::size_t lb = active_sig_layers[k + 1];
        adj_stack[{la, lb}] = resolve_adjacent_layer_stack(pcb, cu_layers, la, lb, layer_has_ref_plane);
    }

    // 5. Exact 1D interval sweep on every segment against same-layer and adjacent-layer neighbors.
    struct RawSpanHit {
        double u0 = 0.0;
        double u1 = 0.0;
        double xy_gap_um = 0.0;
        double mate_width_um = 0.0;
    };

    // Map: (net_a < net_b) -> LayerAccumKey -> LayerAccum.
    std::map<std::pair<std::string, std::string>, std::map<LayerAccumKey, LayerAccum>> accum;
    std::vector<std::size_t> cand_indices;

    auto process_segment_against_layer = [&](std::size_t seg_idx, std::size_t target_layer_idx) {
        const TrackSeg& sa = segs[seg_idx];
        const bool same_layer = (sa.layer_idx == target_layer_idx);
        const double max_xy_gap = same_layer ? scan_same_gap_um : scan_adj_xy_gap_um;
        grids[target_layer_idx].query(sa.bbox, max_xy_gap + 50.0, cand_indices);
        if (cand_indices.empty()) return;

        // Group parallel hits by mate net name for exact 1D non-overlapping interval resolution.
        std::map<std::string, std::vector<RawSpanHit>> hits_by_mate;
        for (std::size_t j : cand_indices) {
            const TrackSeg& sb = segs[j];
            if (sb.net == sa.net) continue;
            if (std::abs(dot(sa.tangent, sb.tangent)) < cos_ang_tol) continue;

            // Project sb onto sa's centerline [0, sa.length_um].
            const double p0 = dot(sb.a - sa.a, sa.tangent);
            const double p1 = dot(sb.b - sa.a, sa.tangent);
            const double u0 = std::max(0.0, std::min(p0, p1));
            const double u1 = std::min(sa.length_um, std::max(p0, p1));
            if (u1 - u0 <= 1e-4) continue;

            // Evaluate perpendicular edge-to-edge gap at overlap midpoint.
            const double um = 0.5 * (u0 + u1);
            const Vec2 pa_mid = sa.a + sa.tangent * um;
            const double sb_t = std::clamp(dot(pa_mid - sb.a, sb.tangent), 0.0, sb.length_um);
            const Vec2 pb_mid = sb.a + sb.tangent * sb_t;
            const double cc_dist = std::abs(dot(pb_mid - pa_mid, sa.normal));
            const double half_w = 0.5 * (sa.width_um + sb.width_um);
            const double xy_gap = std::max(0.0, cc_dist - half_w);
            if (same_layer) {
                if (xy_gap > scan_same_gap_um + kEpsUm) continue;
            } else {
                if (cc_dist > half_w + scan_adj_xy_gap_um + kEpsUm) continue;
            }
            hits_by_mate[sb.net].push_back({u0, u1, xy_gap, sb.width_um});
        }

        if (hits_by_mate.empty()) return;

        const std::size_t la_canon = std::min(sa.layer_idx, target_layer_idx);
        const std::size_t lb_canon = std::max(sa.layer_idx, target_layer_idx);
        std::vector<std::string> intervening_layers;
        if (!same_layer) {
            for (std::size_t k = la_canon + 1; k < lb_canon; ++k) {
                intervening_layers.push_back(cu_layers[k]);
            }
        }
        std::optional<double> vert_gap;
        if (!same_layer) {
            const auto it = adj_stack.find({la_canon, lb_canon});
            if (it != adj_stack.end()) vert_gap = it->second.vertical_gap_um;
        }

        for (const auto& [mate_net, hits] : hits_by_mate) {
            // Exact 1D breakpoint sweep along sa: picks minimum gap on every covered sub-interval,
            // preventing any double-counting and guaranteeing subdivision invariance.
            std::vector<double> cuts;
            cuts.reserve(hits.size() * 2);
            for (const auto& h : hits) {
                cuts.push_back(h.u0);
                cuts.push_back(h.u1);
            }
            std::sort(cuts.begin(), cuts.end());
            std::vector<double> uniq;
            for (double c : cuts) {
                if (uniq.empty() || c - uniq.back() > 1e-5) uniq.push_back(c);
            }

            const bool sa_is_first = (sa.net < mate_net);
            const std::pair<std::string, std::string> pair_key =
                sa_is_first ? std::make_pair(sa.net, mate_net) : std::make_pair(mate_net, sa.net);
            auto& pair_map = accum[pair_key];

            for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
                const double c0 = uniq[k];
                const double c1 = uniq[k + 1];
                const double sub_len = c1 - c0;
                if (sub_len <= 1e-4) continue;
                const double cm = 0.5 * (c0 + c1);

                double best_xy_gap = std::numeric_limits<double>::infinity();
                double best_mate_w = 0.0;
                for (const auto& h : hits) {
                    if (cm >= h.u0 - 1e-6 && cm <= h.u1 + 1e-6) {
                        if (h.xy_gap_um < best_xy_gap) {
                            best_xy_gap = h.xy_gap_um;
                            best_mate_w = h.mate_width_um;
                        }
                    }
                }
                if (!std::isfinite(best_xy_gap)) continue;

                const Vec2 sp0 = sa.a + sa.tangent * c0;
                const Vec2 sp1 = sa.a + sa.tangent * c1;
                const double wa = sa_is_first ? sa.width_um : best_mate_w;
                const double wb = sa_is_first ? best_mate_w : sa.width_um;

                if (same_layer) {
                    LayerAccumKey lkey{la_canon, lb_canon, false, {}};
                    pair_map[lkey].pieces.push_back(
                        {0.5 * sub_len, best_xy_gap, best_xy_gap, wa, wb, sp0, sp1});
                } else {
                    const auto shields =
                        classify_plane_shielding(sp0, sp1, intervening_layers, ref_polys_by_layer);
                    for (const auto& sh : shields) {
                        if (sh.shielded && !options.include_shielded_adjacent) continue;
                        const double piece_len = 0.5 * sub_len * (sh.t1 - sh.t0);
                        if (piece_len <= 1e-5) continue;
                        const Vec2 q0 = sp0 + (sp1 - sp0) * sh.t0;
                        const Vec2 q1 = sp0 + (sp1 - sp0) * sh.t1;
                        const double reported_gap = vert_gap ? std::hypot(*vert_gap, best_xy_gap) : best_xy_gap;
                        LayerAccumKey lkey{la_canon, lb_canon, sh.shielded, sh.plane_layer};
                        pair_map[lkey].pieces.push_back(
                            {piece_len, reported_gap, best_xy_gap, wa, wb, q0, q1});
                    }
                }
            }
        }
    };

    for (std::size_t i = 0; i < segs.size(); ++i) {
        process_segment_against_layer(i, segs[i].layer_idx);
        for (std::size_t adj_idx : adjacent_targets[segs[i].layer_idx]) {
            process_segment_against_layer(i, adj_idx);
        }
    }

    // 6. Build exemption sets (differential pairs, length groups, permitted groups).
    std::set<std::pair<std::string, std::string>> diff_pair_nets;
    auto add_dp = [&](const std::string& p, const std::string& n) {
        if (p.empty() || n.empty() || p == n) return;
        diff_pair_nets.insert(p < n ? std::make_pair(p, n) : std::make_pair(n, p));
    };
    for (const auto& dp : read_pair_intents_from_pcb(pcb)) add_dp(dp.net_p, dp.net_n);
    for (const auto& dp : discover_diff_pairs_by_name(pcb)) add_dp(dp.net_p, dp.net_n);
    for (const auto& [p, n] : options.explicit_diff_pairs) add_dp(p, n);

    auto in_same_group = [](const std::vector<ParallelRunGroupSpec>& groups,
                            std::string_view na, std::string_view nb, std::string& group_name_out) {
        for (const auto& g : groups) {
            if (matches_any_pattern(g.net_patterns, na) && matches_any_pattern(g.net_patterns, nb)) {
                group_name_out = g.name;
                return true;
            }
        }
        return false;
    };

    auto pair_matches_aggressor_victim = [&](std::string_view na, std::string_view nb) {
        const bool has_agg = !options.spec.aggressors.empty();
        const bool has_vic = !options.spec.victims.empty();
        if (!has_agg && !has_vic) return true;
        if (has_agg && has_vic) {
            return (matches_any_pattern(options.spec.aggressors, na) &&
                    matches_any_pattern(options.spec.victims, nb)) ||
                   (matches_any_pattern(options.spec.aggressors, nb) &&
                    matches_any_pattern(options.spec.victims, na));
        }
        if (has_agg) {
            return matches_any_pattern(options.spec.aggressors, na) ||
                   matches_any_pattern(options.spec.aggressors, nb);
        }
        return matches_any_pattern(options.spec.victims, na) ||
               matches_any_pattern(options.spec.victims, nb);
    };

    // Memoization cache for 2D MoM backward coupling.
    std::map<CouplingCacheKey, BackwardCouplingEstimate> coupling_cache;
    auto cached_coupling = [&](const LayerStackContext& sctx, double wa, double wb,
                               double xy_gap_um) -> BackwardCouplingEstimate {
        if (options.geometry_only) return {false, 0, 0, 0, {}, "geometry only"};
        if (!sctx.coupling_ready) {
            BackwardCouplingEstimate e;
            e.topology = sctx.topology;
            e.unavailable_reason = sctx.unavailable_reason;
            return e;
        }
        auto q_um = [](double v) { return static_cast<long long>(std::llround(v * 10.0)); };
        auto q_er = [](double v) { return static_cast<long long>(std::llround(v * 1000.0)); };
        int topo_id = 0;
        if (sctx.topology == "microstrip") topo_id = 1;
        else if (sctx.topology == "stripline") topo_id = 2;
        else if (sctx.topology == "broadside_stripline") topo_id = 3;
        else if (sctx.topology == "broadside_microstrip") topo_id = 4;
        // Canonicalize width ordering for symmetric same-layer caching.
        double w1 = wa, w2 = wb;
        if (topo_id == 1 || topo_id == 2) {
            if (w1 > w2) std::swap(w1, w2);
        }
        CouplingCacheKey key{topo_id,          q_um(w1),        q_um(w2),
                             q_um(xy_gap_um),  q_um(sctx.copper_thickness_um),
                             q_um(sctx.h1_um), q_er(sctx.er1),
                             q_um(sctx.h2_um), q_er(sctx.er2),
                             q_um(sctx.h_sep_um), q_er(sctx.er_sep)};
        const auto it = coupling_cache.find(key);
        if (it != coupling_cache.end()) return it->second;
        const BackwardCouplingEstimate est = estimate_backward_coupling(
            sctx.topology, w1, w2, xy_gap_um, sctx.copper_thickness_um,
            sctx.h1_um, sctx.er1, sctx.h2_um, sctx.er2, sctx.h_sep_um, sctx.er_sep);
        coupling_cache.emplace(key, est);
        return est;
    };

    // 7. Assemble pair reports and evaluate any declared limits.
    for (const auto& [pair_key, layer_map] : accum) {
        const auto& [net_a, net_b] = pair_key;

        ParallelRunPairReport pair_rep;
        pair_rep.net_a = net_a;
        pair_rep.net_b = net_b;
        if (rules) {
            pair_rep.classes_a = rules->net_classes_for_net(net_a);
            pair_rep.classes_b = rules->net_classes_for_net(net_b);
        }

        // Exemptions.
        std::string group_name;
        if (options.spec.exempt_diff_pairs && diff_pair_nets.count(pair_key)) {
            pair_rep.exempt = true;
            pair_rep.exemption_reason = "diff_pair";
        } else if (options.spec.exempt_length_groups &&
                   in_same_group(options.length_groups, net_a, net_b, group_name)) {
            pair_rep.exempt = true;
            pair_rep.exemption_reason = group_name.empty() ? "length_group" : ("length_group:" + group_name);
        } else if (in_same_group(options.spec.permitted_groups, net_a, net_b, group_name)) {
            pair_rep.exempt = true;
            pair_rep.exemption_reason = group_name.empty() ? "permitted_group" : ("permitted_group:" + group_name);
        }
        pair_rep.matches_aggressor_victim = pair_matches_aggressor_victim(net_a, net_b);

        double pair_min_gap = std::numeric_limits<double>::infinity();
        double worst_unshielded_len_for_h = -1.0;
        std::vector<ParallelPiece> all_unshielded_pieces;

        for (const auto& [lkey, lacc] : layer_map) {
            if (lacc.pieces.empty()) continue;
            double len_sum = 0.0;
            double gap_len_sum = 0.0;
            double min_gap = std::numeric_limits<double>::infinity();
            double min_xy_gap = std::numeric_limits<double>::infinity();
            double wa_len_sum = 0.0;
            double wb_len_sum = 0.0;
            double best_witness_score = std::numeric_limits<double>::infinity();
            Vec2 witness_p0{};
            Vec2 witness_p1{};
            double min_gap_wa = 0.0;
            double min_gap_wb = 0.0;

            for (const auto& pc : lacc.pieces) {
                len_sum += pc.length_um;
                gap_len_sum += pc.length_um * pc.gap_um;
                wa_len_sum += pc.length_um * pc.width_a_um;
                wb_len_sum += pc.length_um * pc.width_b_um;
                if (pc.gap_um < min_gap) {
                    min_gap = pc.gap_um;
                    min_gap_wa = pc.width_a_um;
                    min_gap_wb = pc.width_b_um;
                }
                if (pc.xy_gap_um < min_xy_gap) min_xy_gap = pc.xy_gap_um;
                // Witness: prefer smallest gap, tie-break by longest piece.
                const double score = pc.gap_um - pc.length_um * 1e-6;
                if (score < best_witness_score) {
                    best_witness_score = score;
                    witness_p0 = pc.p0;
                    witness_p1 = pc.p1;
                }
                if (!lkey.plane_between) all_unshielded_pieces.push_back(pc);
            }
            if (len_sum <= 1e-3) continue;

            ParallelRunLayerBreakdown lb;
            lb.layer_a = cu_layers[lkey.layer_a_idx];
            lb.layer_b = cu_layers[lkey.layer_b_idx];
            lb.same_layer = (lkey.layer_a_idx == lkey.layer_b_idx);
            lb.reference_plane_between = lkey.plane_between;
            lb.intervening_plane_layer = lkey.intervening_plane_layer;
            lb.length_um = len_sum;
            lb.min_gap_um = min_gap;
            lb.weighted_avg_gap_um = gap_len_sum / len_sum;
            lb.min_xy_gap_um = min_xy_gap;
            lb.representative_width_a_um = (min_gap_wa > 0.0) ? min_gap_wa : (wa_len_sum / len_sum);
            lb.representative_width_b_um = (min_gap_wb > 0.0) ? min_gap_wb : (wb_len_sum / len_sum);
            lb.witness_pos_um = witness_p0;
            lb.witness_end_um = witness_p1;

            if (lb.reference_plane_between) {
                lb.topology = "shielded";
                lb.coupling_unavailable_reason =
                    "shielded by intervening reference plane on " + lb.intervening_plane_layer;
                pair_rep.total_adjacent_shielded_length_um += len_sum;
            } else {
                const LayerStackContext& sctx = lb.same_layer
                                                    ? same_stack[lkey.layer_a_idx]
                                                    : adj_stack.at({lkey.layer_a_idx, lkey.layer_b_idx});
                lb.topology = sctx.topology;
                lb.height_above_ref_um = sctx.height_above_ref_um;
                lb.upper_ref_height_um = sctx.upper_ref_height_um;
                lb.vertical_gap_um = sctx.vertical_gap_um;

                const BackwardCouplingEstimate est = cached_coupling(
                    sctx, lb.representative_width_a_um, lb.representative_width_b_um, lb.min_xy_gap_um);
                if (est.available) {
                    lb.backward_coupling_kb = est.kb;
                } else {
                    lb.coupling_unavailable_reason = est.unavailable_reason;
                }

                if (lb.same_layer) pair_rep.total_same_layer_length_um += len_sum;
                else pair_rep.total_adjacent_unshielded_length_um += len_sum;
                pair_rep.total_unshielded_length_um += len_sum;
                if (min_gap < pair_min_gap) pair_min_gap = min_gap;
                if (lb.height_above_ref_um && len_sum > worst_unshielded_len_for_h) {
                    worst_unshielded_len_for_h = len_sum;
                    pair_rep.height_above_ref_um = lb.height_above_ref_um;
                }
                if (lb.backward_coupling_kb) {
                    if (!pair_rep.max_backward_coupling_kb ||
                        *lb.backward_coupling_kb > *pair_rep.max_backward_coupling_kb) {
                        pair_rep.max_backward_coupling_kb = lb.backward_coupling_kb;
                    }
                } else if (pair_rep.coupling_unavailable_reason.empty()) {
                    pair_rep.coupling_unavailable_reason = lb.coupling_unavailable_reason;
                }
            }
            pair_rep.by_layer.push_back(std::move(lb));
        }

        const double total_any = pair_rep.total_unshielded_length_um + pair_rep.total_adjacent_shielded_length_um;
        if (total_any < min_report_len_um - kEpsUm) continue;
        pair_rep.min_gap_um = std::isfinite(pair_min_gap) ? pair_min_gap : 0.0;

        // Sort layer breakdowns deterministically: unshielded first, highest Kb / length first.
        std::sort(pair_rep.by_layer.begin(), pair_rep.by_layer.end(),
                  [](const ParallelRunLayerBreakdown& a, const ParallelRunLayerBreakdown& b) {
                      if (a.reference_plane_between != b.reference_plane_between)
                          return !a.reference_plane_between;
                      const double ka = a.backward_coupling_kb.value_or(-1.0);
                      const double kb = b.backward_coupling_kb.value_or(-1.0);
                      if (std::abs(ka - kb) > 1e-9) return ka > kb;
                      if (std::abs(a.length_um - b.length_um) > 1e-3) return a.length_um > b.length_um;
                      return std::tie(a.layer_a, a.layer_b) < std::tie(b.layer_a, b.layer_b);
                  });

        // Evaluate declared limits on non-exempt pairs with unshielded runs.
        if (report.has_limits && !pair_rep.exempt && pair_rep.total_unshielded_length_um > 1e-3) {
            const ParallelRunLayerBreakdown* worst_lb = nullptr;
            for (const auto& lb : pair_rep.by_layer) {
                if (!lb.reference_plane_between) {
                    worst_lb = &lb;
                    break;
                }
            }
            const auto add_witness_loc = [&](ParallelRunFinding& f) {
                if (worst_lb) {
                    f.layer_a = worst_lb->layer_a;
                    f.layer_b = worst_lb->layer_b;
                    f.same_layer = worst_lb->same_layer;
                    f.gap_um = worst_lb->min_gap_um;
                    f.height_above_ref_um = worst_lb->height_above_ref_um;
                    f.pos_um = worst_lb->witness_pos_um;
                    f.end_um = worst_lb->witness_end_um;
                }
            };

            auto length_within_gap = [&](double max_gap_um) {
                double sum = 0.0;
                for (const auto& pc : all_unshielded_pieces) {
                    if (pc.gap_um <= max_gap_um + kEpsUm) sum += pc.length_um;
                }
                return sum;
            };

            // A. Allegro-style net-class Max Parallel (gap, length) rules.
            auto net_matches_class = [&](const std::vector<std::string>& classes, std::string_view rule_cls) {
                if (rule_cls == "*") return true;
                for (const auto& c : classes) {
                    if (glob_match(rule_cls, c)) return true;
                }
                // Match "Default" when no explicit net class assignment exists in .kicad_pro.
                if (classes.empty() && glob_match(rule_cls, "Default")) return true;
                return false;
            };
            for (const auto& cr : options.spec.class_rules) {
                if (!net_matches_class(pair_rep.classes_a, cr.net_class) &&
                    !net_matches_class(pair_rep.classes_b, cr.net_class)) {
                    continue;
                }
                for (const auto& lim : cr.limits) {
                    const double len_um = length_within_gap(lim.max_gap_um);
                    if (len_um > lim.max_length_um + kEpsUm) {
                        ParallelRunFinding f;
                        f.kind = ParallelRunFindingKind::LengthExceeded;
                        f.severity = "error";
                        f.net_a = net_a;
                        f.net_b = net_b;
                        f.rule_source = "class:" + cr.net_class;
                        f.measured_value = len_um / 1000.0;
                        f.limit_value = lim.max_length_um / 1000.0;
                        f.units = "mm";
                        add_witness_loc(f);
                        f.gap_um = pair_rep.min_gap_um;
                        f.message = "Nets '" + net_a + "' and '" + net_b + "' run in parallel for " +
                                    format_num(f.measured_value, 3) + " mm at gap <= " +
                                    format_num(lim.max_gap_um / 1000.0, 3) + " mm, above class '" + cr.net_class +
                                    "' limit " + format_num(f.limit_value, 3) + " mm.";
                        report.findings.push_back(std::move(f));
                        break;  // Report tightest breached tier per class rule.
                    }
                }
            }

            // B. Plan aggressor/victim length limit.
            if (options.spec.max_length_mm && pair_rep.matches_aggressor_victim) {
                const double gap_cap_um = options.spec.max_gap_mm
                                              ? (*options.spec.max_gap_mm * 1000.0)
                                              : std::numeric_limits<double>::infinity();
                const double len_um = std::isfinite(gap_cap_um) ? length_within_gap(gap_cap_um)
                                                                : pair_rep.total_unshielded_length_um;
                const double limit_um = (*options.spec.max_length_mm) * 1000.0;
                if (len_um > limit_um + kEpsUm) {
                    ParallelRunFinding f;
                    f.kind = ParallelRunFindingKind::LengthExceeded;
                    f.severity = "error";
                    f.net_a = net_a;
                    f.net_b = net_b;
                    f.rule_source = "plan:max_length_mm";
                    f.measured_value = len_um / 1000.0;
                    f.limit_value = *options.spec.max_length_mm;
                    f.units = "mm";
                    add_witness_loc(f);
                    f.message = "Nets '" + net_a + "' and '" + net_b + "' run in parallel for " +
                                format_num(f.measured_value, 3) + " mm, above plan limit " +
                                format_num(f.limit_value, 3) + " mm.";
                    report.findings.push_back(std::move(f));
                }
            }

            // C. Plan backward-coupling Kb limit (never give a pass without a stackup!).
            if (options.spec.max_backward_coupling && pair_rep.matches_aggressor_victim) {
                bool any_missing_kb = false;
                std::string missing_reason;
                for (const auto& lb : pair_rep.by_layer) {
                    if (lb.reference_plane_between) continue;
                    if (!lb.backward_coupling_kb) {
                        any_missing_kb = true;
                        if (missing_reason.empty()) missing_reason = lb.coupling_unavailable_reason;
                    }
                }
                if (pair_rep.max_backward_coupling_kb &&
                    *pair_rep.max_backward_coupling_kb > *options.spec.max_backward_coupling + 1e-9) {
                    ParallelRunFinding f;
                    f.kind = ParallelRunFindingKind::CouplingExceeded;
                    f.severity = "error";
                    f.net_a = net_a;
                    f.net_b = net_b;
                    f.rule_source = "plan:max_backward_coupling";
                    f.measured_value = *pair_rep.max_backward_coupling_kb;
                    f.limit_value = *options.spec.max_backward_coupling;
                    f.units = "ratio";
                    add_witness_loc(f);
                    f.message = "Estimated backward coupling Kb=" + format_num(f.measured_value, 4) +
                                " between '" + net_a + "' and '" + net_b + "' exceeds limit " +
                                format_num(f.limit_value, 4) + ".";
                    report.findings.push_back(std::move(f));
                } else if (any_missing_kb || !pair_rep.max_backward_coupling_kb) {
                    ParallelRunFinding f;
                    f.kind = ParallelRunFindingKind::Unassessed;
                    f.severity = "warning";
                    f.net_a = net_a;
                    f.net_b = net_b;
                    f.rule_source = "plan:max_backward_coupling";
                    f.measured_value = 0.0;
                    f.limit_value = *options.spec.max_backward_coupling;
                    f.units = "ratio";
                    add_witness_loc(f);
                    f.message = "Cannot verify backward coupling limit for '" + net_a + "' and '" + net_b +
                                "': " + (missing_reason.empty() ? "stackup or reference plane unavailable" : missing_reason) +
                                ".";
                    report.findings.push_back(std::move(f));
                }
            }
        }

        if (pair_rep.exempt) ++report.pairs_exempt;
        report.pairs.push_back(std::move(pair_rep));
    }

    report.pairs_measured = static_cast<int>(report.pairs.size());

    // Deterministic ranking: highest backward coupling Kb first when available,
    // then longest unshielded parallel length, smallest gap, canonical net names.
    std::sort(report.pairs.begin(), report.pairs.end(),
              [](const ParallelRunPairReport& a, const ParallelRunPairReport& b) {
                  const bool a_has = a.max_backward_coupling_kb.has_value();
                  const bool b_has = b.max_backward_coupling_kb.has_value();
                  if (a_has != b_has) return a_has;
                  if (a_has && std::abs(*a.max_backward_coupling_kb - *b.max_backward_coupling_kb) > 1e-6) {
                      return *a.max_backward_coupling_kb > *b.max_backward_coupling_kb;
                  }
                  if (std::abs(a.total_unshielded_length_um - b.total_unshielded_length_um) > 1e-3) {
                      return a.total_unshielded_length_um > b.total_unshielded_length_um;
                  }
                  if (std::abs(a.min_gap_um - b.min_gap_um) > 1e-3) {
                      return a.min_gap_um < b.min_gap_um;
                  }
                  return std::tie(a.net_a, a.net_b) < std::tie(b.net_a, b.net_b);
              });

    std::sort(report.findings.begin(), report.findings.end(),
              [](const ParallelRunFinding& a, const ParallelRunFinding& b) {
                  if (a.kind != b.kind) return static_cast<int>(a.kind) < static_cast<int>(b.kind);
                  if (std::abs(a.measured_value - b.measured_value) > 1e-6) {
                      return a.measured_value > b.measured_value;
                  }
                  return std::tie(a.net_a, a.net_b, a.rule_source) < std::tie(b.net_a, b.net_b, b.rule_source);
              });

    if (report.has_limits) {
        bool any_fail = false;
        bool any_unassessed = false;
        for (const auto& f : report.findings) {
            if (f.kind == ParallelRunFindingKind::Unassessed) any_unassessed = true;
            else any_fail = true;
        }
        if (any_fail) report.status = "fail";
        else if (any_unassessed || coupling_without_stackup) report.status = "unassessed";
        else report.status = "pass";
    }
    return report;
}

// ---------------------------------------------------------------------------
// Deterministic JSON & HTML formatters
// ---------------------------------------------------------------------------

std::string format_parallel_runs_json(const ParallelRunReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "    \"status\": " << json_escape(report.status) << ",\n";
    o << "    \"has_limits\": " << (report.has_limits ? "true" : "false") << ",\n";
    o << "    \"stackup_available\": " << (report.stackup_available ? "true" : "false") << ",\n";
    o << "    \"coupling_formula\": " << json_escape(report.coupling_formula) << ",\n";
    o << "    \"coupling_limits\": [";
    for (std::size_t i = 0; i < report.coupling_limits.size(); ++i) {
        if (i) o << ",";
        o << json_escape(report.coupling_limits[i]);
    }
    o << "],\n";
    o << "    \"pairs_measured\": " << report.pairs_measured << ",\n";
    o << "    \"pairs_exempt\": " << report.pairs_exempt << ",\n";
    o << "    \"findings\": [\n";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        o << "      {"
          << "\"code\":" << json_escape(parallel_run_finding_kind_name(f.kind)) << ","
          << "\"severity\":" << json_escape(f.severity) << ","
          << "\"net_a\":" << json_escape(f.net_a) << ","
          << "\"net_b\":" << json_escape(f.net_b) << ","
          << "\"layer_a\":" << json_escape(f.layer_a) << ","
          << "\"layer_b\":" << json_escape(f.layer_b) << ","
          << "\"same_layer\":" << (f.same_layer ? "true" : "false") << ","
          << "\"rule_source\":" << json_escape(f.rule_source) << ","
          << "\"measured_value\":" << json_num(f.measured_value, 4) << ","
          << "\"limit_value\":" << json_num(f.limit_value, 4) << ","
          << "\"units\":" << json_escape(f.units) << ","
          << "\"gap_mm\":" << json_opt_num(f.gap_um, 0.001, 4) << ","
          << "\"height_above_ref_mm\":" << json_opt_num(f.height_above_ref_um, 0.001, 4) << ","
          << "\"pos_mm\":[" << json_num(f.pos_um.x / 1000.0, 4) << "," << json_num(f.pos_um.y / 1000.0, 4) << "],"
          << "\"end_mm\":[" << json_num(f.end_um.x / 1000.0, 4) << "," << json_num(f.end_um.y / 1000.0, 4) << "],"
          << "\"message\":" << json_escape(f.message)
          << "}" << (i + 1 < report.findings.size() ? "," : "") << "\n";
    }
    o << "    ],\n";
    o << "    \"pairs\": [\n";
    for (std::size_t i = 0; i < report.pairs.size(); ++i) {
        const auto& p = report.pairs[i];
        o << "      {"
          << "\"net_a\":" << json_escape(p.net_a) << ","
          << "\"net_b\":" << json_escape(p.net_b) << ","
          << "\"total_same_layer_length_mm\":" << json_num(p.total_same_layer_length_um / 1000.0, 4) << ","
          << "\"total_adjacent_unshielded_length_mm\":" << json_num(p.total_adjacent_unshielded_length_um / 1000.0, 4)
          << ","
          << "\"total_adjacent_shielded_length_mm\":" << json_num(p.total_adjacent_shielded_length_um / 1000.0, 4)
          << ","
          << "\"total_unshielded_length_mm\":" << json_num(p.total_unshielded_length_um / 1000.0, 4) << ","
          << "\"min_gap_mm\":" << json_num(p.min_gap_um / 1000.0, 4) << ","
          << "\"height_above_ref_mm\":" << json_opt_num(p.height_above_ref_um, 0.001, 4) << ","
          << "\"max_backward_coupling_kb\":" << json_opt_num(p.max_backward_coupling_kb, 1.0, 5) << ","
          << "\"coupling_unavailable_reason\":"
          << (p.coupling_unavailable_reason.empty() ? "null" : json_escape(p.coupling_unavailable_reason)) << ","
          << "\"exempt\":" << (p.exempt ? "true" : "false") << ","
          << "\"exemption_reason\":" << (p.exemption_reason.empty() ? "null" : json_escape(p.exemption_reason)) << ","
          << "\"by_layer\":[";
        for (std::size_t k = 0; k < p.by_layer.size(); ++k) {
            const auto& lb = p.by_layer[k];
            if (k) o << ",";
            o << "{"
              << "\"layer_a\":" << json_escape(lb.layer_a) << ","
              << "\"layer_b\":" << json_escape(lb.layer_b) << ","
              << "\"same_layer\":" << (lb.same_layer ? "true" : "false") << ","
              << "\"reference_plane_between\":" << (lb.reference_plane_between ? "true" : "false") << ","
              << "\"intervening_plane_layer\":"
              << (lb.intervening_plane_layer.empty() ? "null" : json_escape(lb.intervening_plane_layer)) << ","
              << "\"length_mm\":" << json_num(lb.length_um / 1000.0, 4) << ","
              << "\"min_gap_mm\":" << json_num(lb.min_gap_um / 1000.0, 4) << ","
              << "\"weighted_avg_gap_mm\":" << json_num(lb.weighted_avg_gap_um / 1000.0, 4) << ","
              << "\"min_xy_gap_mm\":" << json_num(lb.min_xy_gap_um / 1000.0, 4) << ","
              << "\"vertical_gap_mm\":" << json_opt_num(lb.vertical_gap_um, 0.001, 4) << ","
              << "\"height_above_ref_mm\":" << json_opt_num(lb.height_above_ref_um, 0.001, 4) << ","
              << "\"width_a_mm\":" << json_num(lb.representative_width_a_um / 1000.0, 4) << ","
              << "\"width_b_mm\":" << json_num(lb.representative_width_b_um / 1000.0, 4) << ","
              << "\"topology\":" << json_escape(lb.topology) << ","
              << "\"backward_coupling_kb\":" << json_opt_num(lb.backward_coupling_kb, 1.0, 5) << ","
              << "\"coupling_unavailable_reason\":"
              << (lb.coupling_unavailable_reason.empty() ? "null" : json_escape(lb.coupling_unavailable_reason))
              << "}";
        }
        o << "]}" << (i + 1 < report.pairs.size() ? "," : "") << "\n";
    }
    o << "    ]\n  }";
    return o.str();
}

std::string render_parallel_runs_html(const ParallelRunReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>Parallel Runs and Backward Coupling</h2>\n<div class=\"panel\">\n";
    o << "<p class=\"meta\">Status: <code>" << html_escape(report.status)
      << "</code> &middot; Pairs measured: " << report.pairs_measured
      << " &middot; Exempt: " << report.pairs_exempt
      << " &middot; Findings: " << report.findings.size()
      << " &middot; Stackup: " << (report.stackup_available ? "present" : "missing") << "</p>\n";
    o << "<p class=\"meta\">Model: " << html_escape(report.coupling_formula) << "</p>\n";

    if (!report.findings.empty()) {
        o << "<h3>Limit Findings</h3>\n"
          << "<table><thead><tr><th>Code</th><th>Net A</th><th>Net B</th><th>Layers</th>"
          << "<th>Rule</th><th>Measured</th><th>Limit</th><th>Message</th></tr></thead><tbody>\n";
        for (const auto& f : report.findings) {
            const std::string layers = f.same_layer ? f.layer_a : (f.layer_a + " / " + f.layer_b);
            o << "<tr><td><code>" << html_escape(parallel_run_finding_kind_name(f.kind)) << "</code></td>"
              << "<td><code>" << html_escape(f.net_a) << "</code></td>"
              << "<td><code>" << html_escape(f.net_b) << "</code></td>"
              << "<td><code>" << html_escape(layers) << "</code></td>"
              << "<td><code>" << html_escape(f.rule_source) << "</code></td>"
              << "<td>" << format_num(f.measured_value, 4) << " " << html_escape(f.units) << "</td>"
              << "<td>" << format_num(f.limit_value, 4) << " " << html_escape(f.units) << "</td>"
              << "<td>" << html_escape(f.message) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    if (!report.pairs.empty()) {
        const std::size_t limit = std::min<std::size_t>(report.pairs.size(), 50);
        o << "<h3>Top Parallel Net Pairs</h3>\n"
          << "<table><thead><tr><th>Net A</th><th>Net B</th><th>Same-Layer (mm)</th>"
          << "<th>Adjacent Unshielded (mm)</th><th>Adjacent Shielded (mm)</th>"
          << "<th>Min Gap (mm)</th><th>Ref Height (mm)</th><th>Est. Kb</th><th>Note</th></tr></thead><tbody>\n";
        for (std::size_t i = 0; i < limit; ++i) {
            const auto& p = report.pairs[i];
            const std::string note = p.exempt ? ("exempt (" + p.exemption_reason + ")") : p.coupling_unavailable_reason;
            o << "<tr><td><code>" << html_escape(p.net_a) << "</code></td>"
              << "<td><code>" << html_escape(p.net_b) << "</code></td>"
              << "<td>" << format_num(p.total_same_layer_length_um / 1000.0, 3) << "</td>"
              << "<td>" << format_num(p.total_adjacent_unshielded_length_um / 1000.0, 3) << "</td>"
              << "<td>" << format_num(p.total_adjacent_shielded_length_um / 1000.0, 3) << "</td>"
              << "<td>" << format_num(p.min_gap_um / 1000.0, 3) << "</td>"
              << "<td>" << (p.height_above_ref_um ? format_num(*p.height_above_ref_um / 1000.0, 3) : "&mdash;")
              << "</td>"
              << "<td>" << (p.max_backward_coupling_kb ? format_num(*p.max_backward_coupling_kb, 4) : "&mdash;")
              << "</td>"
              << "<td>" << html_escape(note) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
        if (report.pairs.size() > limit) {
            o << "<p class=\"meta\">Showing top " << limit << " of " << report.pairs.size()
              << " pairs (full list in JSON report).</p>\n";
        }
    }
    o << "</div>\n";
    return o.str();
}

}  // namespace kr
