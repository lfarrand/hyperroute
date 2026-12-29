// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEps0 = 8.8541878128e-12;       // F/m
constexpr double kMu0 = 4.0 * kPi * 1e-7;        // H/m
constexpr double kC0 = 2.99792458e8;             // m/s
constexpr double kUmToM = 1e-6;
constexpr double kGeomEps = 1e-6;
constexpr double kConnectTolUm = 2.0;
constexpr double kMinEmittedROhm = 1e-6;
constexpr double kMinEmittedLH = 1e-15;
constexpr double kMinEmittedCF = 1e-18;
constexpr double kMinEmittedK = 1e-4;
constexpr double kMaxEmittedK = 0.995;

// ---------------------------------------------------------------------------
// Deterministic string and formatting helpers
// ---------------------------------------------------------------------------

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string sanitize_spice_ident(std::string_view raw, std::string_view fallback) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '$') {
            out.push_back(static_cast<char>(c));
        } else if (c == '-' || c == '/' || c == ':' || c == '+' || c == '.') {
            out.push_back('_');
        }
    }
    if (out.empty()) out = std::string(fallback);
    if (!std::isalpha(static_cast<unsigned char>(out.front())) && out.front() != '_') {
        out.insert(out.begin(), 'P');
    }
    return out;
}

std::string sanitize_spice_port_part(std::string_view raw, std::string_view fallback) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) out = std::string(fallback);
    return out;
}

std::string fmt_sci(double v, int precision = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-30) return "0";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::scientific << std::setprecision(precision) << v;
    return o.str();
}

std::string fmt_fixed(double v, int prec = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    std::string s = o.str();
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
        switch (c) {
            case '"':  o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b";  break;
            case '\f': o << "\\f";  break;
            case '\n': o << "\\n";  break;
            case '\r': o << "\\r";  break;
            case '\t': o << "\\t";  break;
            default:
                if (c < 0x20u) {
                    o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                      << static_cast<int>(c) << std::dec;
                } else {
                    o << static_cast<char>(c);
                }
                break;
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int prec = 6) {
    if (!std::isfinite(v)) return "null";
    return fmt_fixed(v, prec);
}

// ---------------------------------------------------------------------------
// Dense linear solver and SPD check
// ---------------------------------------------------------------------------

bool solve_dense_linear(std::vector<double> a, std::vector<double> b, std::size_t n,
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
            for (std::size_t j = col; j < n; ++j) {
                std::swap(a[col * n + j], a[pivot * n + j]);
            }
            std::swap(b[col], b[pivot]);
        }
        const double inv_piv = 1.0 / a[col * n + col];
        for (std::size_t row = col + 1; row < n; ++row) {
            const double factor = a[row * n + col] * inv_piv;
            if (factor == 0.0) continue;
            for (std::size_t j = col + 1; j < n; ++j) {
                a[row * n + j] -= factor * a[col * n + j];
            }
            b[row] -= factor * b[col];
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

bool invert_small_matrix(const std::vector<double>& m, std::size_t n, std::vector<double>& inv_out) {
    inv_out.assign(n * n, 0.0);
    for (std::size_t col = 0; col < n; ++col) {
        std::vector<double> rhs(n, 0.0);
        rhs[col] = 1.0;
        std::vector<double> x;
        if (!solve_dense_linear(m, rhs, n, x)) return false;
        for (std::size_t row = 0; row < n; ++row) {
            inv_out[row * n + col] = x[row];
        }
    }
    return true;
}

bool is_symmetric_positive_definite(const std::vector<double>& m, std::size_t n) {
    std::vector<double> chol(n * n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            double sum = m[i * n + j];
            for (std::size_t k = 0; k < j; ++k) {
                sum -= chol[i * n + k] * chol[j * n + k];
            }
            if (i == j) {
                if (!std::isfinite(sum) || sum <= 1e-18) return false;
                chol[i * n + j] = std::sqrt(sum);
            } else {
                chol[i * n + j] = sum / chol[j * n + j];
            }
        }
    }
    return true;
}

// Banded Gaussian elimination with partial pivoting for 2D axisymmetric Laplace.
// Matrix A has size n x n with lower bandwidth kl and upper bandwidth ku.
bool solve_banded_linear(std::size_t n, std::size_t bw,
                         const std::vector<std::vector<std::pair<std::size_t, double>>>& rows,
                         std::vector<double> b, std::vector<double>& x_out) {
    if (n == 0) return false;
    const std::size_t stride = 3 * bw + 1;
    std::vector<double> band(n * stride, 0.0);
    auto at = [&](std::size_t r, std::size_t c) -> double& {
        return band[r * stride + (c + bw - r)];
    };
    for (std::size_t r = 0; r < n; ++r) {
        for (const auto& [c, val] : rows[r]) {
            if (c + bw >= r && c <= r + bw) {
                at(r, c) += val;
            }
        }
    }
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t r_end = std::min(n, k + bw + 1);
        std::size_t piv = k;
        double max_abs = std::abs(at(k, k));
        for (std::size_t r = k + 1; r < r_end; ++r) {
            const double v = std::abs(at(r, k));
            if (v > max_abs) {
                max_abs = v;
                piv = r;
            }
        }
        if (max_abs < 1e-24 || !std::isfinite(max_abs)) return false;
        const std::size_t c_end = std::min(n, k + 2 * bw + 1);
        if (piv != k) {
            for (std::size_t c = k; c < c_end; ++c) {
                std::swap(at(k, c), at(piv, c));
            }
            std::swap(b[k], b[piv]);
        }
        const double inv_piv = 1.0 / at(k, k);
        for (std::size_t r = k + 1; r < r_end; ++r) {
            const double f = at(r, k) * inv_piv;
            if (f == 0.0) continue;
            at(r, k) = 0.0;
            for (std::size_t c = k + 1; c < c_end; ++c) {
                at(r, c) -= f * at(k, c);
            }
            b[r] -= f * b[k];
        }
    }
    x_out.assign(n, 0.0);
    for (std::size_t i = n; i-- > 0;) {
        double sum = b[i];
        const std::size_t c_end = std::min(n, i + 2 * bw + 1);
        for (std::size_t c = i + 1; c < c_end; ++c) {
            sum -= at(i, c) * x_out[c];
        }
        x_out[i] = sum / at(i, i);
        if (!std::isfinite(x_out[i])) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 2D MoM panel geometry and exact analytical log-kernel integration
// ---------------------------------------------------------------------------

struct BemPanel {
    double cx = 0.0;
    double cy = 0.0;
    double tx = 1.0;
    double ty = 0.0;
    double length = 0.0;
    std::size_t conductor = 0;
};

double avg_log_dist_over_panel(double px, double py, const BemPanel& p) {
    const double dx = px - p.cx;
    const double dy = py - p.cy;
    const double u0 = dx * p.tx + dy * p.ty;
    const double v = std::abs(-dx * p.ty + dy * p.tx);
    const double half_l = 0.5 * p.length;
    const double a = u0 + half_l;
    const double b = u0 - half_l;
    if (v <= 1e-12 * p.length) {
        const double ta = (std::abs(a) > 1e-18) ? (a * std::log(std::abs(a)) - a) : 0.0;
        const double tb = (std::abs(b) > 1e-18) ? (b * std::log(std::abs(b)) - b) : 0.0;
        return (ta - tb) / p.length;
    }
    const double v2 = v * v;
    const double term = 0.5 * a * std::log(a * a + v2) - 0.5 * b * std::log(b * b + v2) - p.length +
                        v * (std::atan2(a, v) - std::atan2(b, v));
    return term / p.length;
}

BemPanel mirror_panel_y(const BemPanel& p, double y_plane) {
    BemPanel m = p;
    m.cy = 2.0 * y_plane - p.cy;
    m.ty = -p.ty;
    return m;
}

void append_chebyshev_segment(double x0, double y0, double x1, double y1,
                              int n_seg, std::size_t cond, std::vector<BemPanel>& out) {
    const double dx = x1 - x0;
    const double dy = y1 - y0;
    const double total = std::hypot(dx, dy);
    if (total <= 1e-12 || n_seg < 1) return;
    const double tx = dx / total;
    const double ty = dy / total;
    for (int k = 0; k < n_seg; ++k) {
        const double u0 = 0.5 * (1.0 - std::cos(kPi * static_cast<double>(k) / static_cast<double>(n_seg)));
        const double u1 = 0.5 * (1.0 - std::cos(kPi * static_cast<double>(k + 1) / static_cast<double>(n_seg)));
        const double um = 0.5 * (u0 + u1);
        const double len = (u1 - u0) * total;
        if (len <= 1e-12) continue;
        out.push_back({x0 + dx * um, y0 + dy * um, tx, ty, len, cond});
    }
}

void append_conductor_panels(double cx, double y_bot, double w, double t,
                             std::size_t cond, std::vector<BemPanel>& out) {
    const double x0 = cx - 0.5 * w;
    const double x1 = cx + 0.5 * w;
    if (t <= 0.1) {
        append_chebyshev_segment(x0, y_bot, x1, y_bot, 12, cond, out);
        return;
    }
    const int nw = 10;
    const int nt = 3;
    append_chebyshev_segment(x0, y_bot, x1, y_bot, nw, cond, out);
    append_chebyshev_segment(x0, y_bot + t, x1, y_bot + t, nw, cond, out);
    append_chebyshev_segment(x0, y_bot, x0, y_bot + t, nt, cond, out);
    append_chebyshev_segment(x1, y_bot, x1, y_bot + t, nt, cond, out);
}

bool solve_mom_capacitance_matrix(const std::vector<double>& p_mat,
                                  const std::vector<BemPanel>& panels,
                                  std::size_t n_cond,
                                  std::vector<double>& c_f_per_m) {
    const std::size_t m = panels.size();
    c_f_per_m.assign(n_cond * n_cond, 0.0);
    for (std::size_t src = 0; src < n_cond; ++src) {
        std::vector<double> rhs(m, 0.0);
        for (std::size_t i = 0; i < m; ++i) {
            if (panels[i].conductor == src) rhs[i] = 1.0;
        }
        std::vector<double> q;
        if (!solve_dense_linear(p_mat, rhs, m, q)) return false;
        for (std::size_t i = 0; i < m; ++i) {
            c_f_per_m[panels[i].conductor * n_cond + src] += kEps0 * q[i];
        }
    }
    // Symmetrize Maxwell capacitance matrix.
    for (std::size_t i = 0; i < n_cond; ++i) {
        if (!std::isfinite(c_f_per_m[i * n_cond + i]) || c_f_per_m[i * n_cond + i] <= 0.0) {
            return false;
        }
        for (std::size_t j = i + 1; j < n_cond; ++j) {
            const double avg = 0.5 * (c_f_per_m[i * n_cond + j] + c_f_per_m[j * n_cond + i]);
            c_f_per_m[i * n_cond + j] = avg;
            c_f_per_m[j * n_cond + i] = avg;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// 1D stretched grid generator for 2D axisymmetric via Laplace solver
// ---------------------------------------------------------------------------

std::vector<double> build_stretched_1d_grid(const std::vector<double>& raw_features,
                                            double lo, double hi,
                                            double h_fine, double ratio, int max_pts) {
    std::vector<double> feats;
    feats.push_back(lo);
    feats.push_back(hi);
    for (double f : raw_features) {
        if (std::isfinite(f) && f >= lo - 1e-9 && f <= hi + 1e-9) {
            feats.push_back(std::clamp(f, lo, hi));
        }
    }
    std::sort(feats.begin(), feats.end());
    std::vector<double> uniq;
    for (double f : feats) {
        if (uniq.empty() || f - uniq.back() > 1e-6) uniq.push_back(f);
    }

    std::vector<double> pts;
    pts.push_back(uniq.front());
    for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
        const double a = uniq[k];
        const double b = uniq[k + 1];
        const double span = b - a;
        if (span <= 1e-6) continue;
        if (span <= 3.5 * h_fine) {
            const int n = std::clamp(static_cast<int>(std::ceil(span / h_fine)), 1, 4);
            for (int i = 1; i <= n; ++i) {
                pts.push_back(a + span * static_cast<double>(i) / static_cast<double>(n));
            }
        } else {
            std::vector<double> left{a};
            std::vector<double> right{b};
            double step = h_fine;
            while (true) {
                const double rem = right.back() - left.back();
                if (rem <= 2.3 * step) {
                    const double mid = 0.5 * (left.back() + right.back());
                    if (mid - left.back() > 1e-6 && right.back() - mid > 1e-6) {
                        left.push_back(mid);
                    }
                    break;
                }
                left.push_back(left.back() + step);
                right.push_back(right.back() - step);
                step = std::min(step * ratio, span / 4.0);
            }
            for (std::size_t i = 1; i < left.size(); ++i) pts.push_back(left[i]);
            for (std::size_t i = right.size(); i-- > 0;) pts.push_back(right[i]);
        }
    }
    std::sort(pts.begin(), pts.end());
    std::vector<double> dedup;
    for (double v : pts) {
        if (dedup.empty() || v - dedup.back() > 1e-6) dedup.push_back(v);
    }
    // Keep feature nodes if grid exceeds max_pts by coarsening only interior non-feature points.
    while (static_cast<int>(dedup.size()) > max_pts) {
        std::vector<double> next;
        next.reserve(dedup.size());
        bool dropped = false;
        for (std::size_t i = 0; i < dedup.size(); ++i) {
            bool is_feat = false;
            for (double f : uniq) {
                if (std::abs(dedup[i] - f) <= 1e-5) {
                    is_feat = true;
                    break;
                }
            }
            if (!is_feat && (i % 2 == 1) && i + 1 < dedup.size()) {
                dropped = true;
                continue;
            }
            next.push_back(dedup[i]);
        }
        if (!dropped) break;
        dedup.swap(next);
    }
    return dedup;
}

// ---------------------------------------------------------------------------
// Stackup & board geometry helpers
// ---------------------------------------------------------------------------

bool is_reference_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty()) return false;
    return low == "gnd" || low == "agnd" || low == "dgnd" || low == "pgnd" || low == "vss" ||
           low == "gndd" || low == "gnda" || low == "gndpwr" || low == "gndref" ||
           low.find("gnd") != std::string::npos || low.find("vss") != std::string::npos;
}

std::set<std::string> resolve_reference_nets(const KiCadPcb& pcb,
                                             const std::vector<std::string>& explicit_refs) {
    if (!explicit_refs.empty()) {
        return std::set<std::string>(explicit_refs.begin(), explicit_refs.end());
    }
    std::set<std::string> refs;
    std::set<std::string> power_layers;
    for (const auto& l : pcb.layers) {
        if (l.kind == KiCadLayerKind::Power) power_layers.insert(l.canonical_name);
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        if (is_reference_net_name(z.net_name)) {
            refs.insert(z.net_name);
            continue;
        }
        for (const auto& l : z.layers) {
            if (power_layers.count(l) && !z.filled_polygons.empty()) {
                refs.insert(z.net_name);
            }
        }
    }
    for (const auto& n : pcb.nets) {
        if (is_reference_net_name(n.name)) refs.insert(n.name);
    }
    return refs;
}

struct DielectricSpan {
    bool from_stackup = false;
    double thickness_um = 200.0;
    double er = 4.5;
    double df = 0.02;
};

DielectricSpan resolve_dielectric_span(const KiCadPcb& pcb,
                                       const std::vector<std::string>& cu_layers,
                                       std::size_t ia, std::size_t ib,
                                       const PexOptions& opt) {
    DielectricSpan out;
    out.thickness_um = opt.default_dielectric_um;
    out.er = opt.default_er;
    out.df = opt.default_df;
    if (ia == ib || ia >= cu_layers.size() || ib >= cu_layers.size()) return out;
    if (ia > ib) std::swap(ia, ib);

    if (pcb.stackup.has_stackup) {
        double h_diel = 0.0;
        double h_over_er = 0.0;
        double h_df_sum = 0.0;
        double h_cu_mid = 0.0;
        bool ok = true;
        for (std::size_t k = ia; k < ib; ++k) {
            const auto plies = pcb.stackup.dielectrics_between(cu_layers[k], cu_layers[k + 1]);
            if (plies.empty()) {
                ok = false;
                break;
            }
            for (const auto* d : plies) {
                if (!d->thickness_um || !std::isfinite(*d->thickness_um) || *d->thickness_um <= 0.0 ||
                    !d->epsilon_r || !std::isfinite(*d->epsilon_r) || *d->epsilon_r < 1.0) {
                    ok = false;
                    break;
                }
                h_diel += *d->thickness_um;
                h_over_er += (*d->thickness_um) / (*d->epsilon_r);
                const double ply_df = (d->loss_tangent && std::isfinite(*d->loss_tangent) && *d->loss_tangent >= 0.0)
                                          ? *d->loss_tangent
                                          : opt.default_df;
                h_df_sum += (*d->thickness_um) * ply_df;
            }
            if (!ok) break;
            if (k + 1 < ib) {
                const auto* cu = pcb.stackup.find_copper(cu_layers[k + 1]);
                if (cu && cu->thickness_um && *cu->thickness_um > 0.0) {
                    h_cu_mid += *cu->thickness_um;
                } else {
                    h_cu_mid += opt.default_copper_thickness_um;
                }
            }
        }
        if (ok && h_diel > kGeomEps && h_over_er > 0.0) {
            out.from_stackup = true;
            out.thickness_um = h_diel + h_cu_mid;
            out.er = h_diel / h_over_er;
            out.df = h_df_sum / h_diel;
            return out;
        }
    }

    // Fallback: proportional to layer index gap using board thickness when present.
    const double steps = static_cast<double>(ib - ia);
    const double total_steps = static_cast<double>(std::max<std::size_t>(1, cu_layers.size() - 1));
    if (pcb.stackup.board_thickness_um && *pcb.stackup.board_thickness_um > 0.0) {
        const double usable = std::max(50.0, *pcb.stackup.board_thickness_um - 2.0 * opt.default_copper_thickness_um);
        out.thickness_um = usable * (steps / total_steps);
    } else {
        out.thickness_um = opt.default_dielectric_um * steps;
    }
    return out;
}

struct LayerPexContext {
    std::string name;
    std::size_t layer_idx = 0;
    double z_center_um = 0.0;
    double copper_thickness_um = 35.0;
    PexLineTopology topology = PexLineTopology::Isolated;
    double h1_um = 200.0;
    double er1 = 4.5;
    double h2_um = 0.0;
    double er2 = 4.5;
    double df = 0.02;
    double er_eff_approx = 3.5;
    bool has_ref_plane = false;
};

struct RawSeg {
    std::string net;
    std::size_t layer_idx = 0;
    Vec2 a;
    Vec2 b;
    double width_um = 200.0;
    bool is_pour = false;
};

struct SplitSeg {
    std::string net;
    std::size_t layer_idx = 0;
    Vec2 a;
    Vec2 b;
    Vec2 tangent;
    Vec2 normal;
    double length_um = 0.0;
    double width_um = 200.0;
    bool is_pour = false;
    Box bbox;
};

struct LineCacheKey {
    int topo = 0;
    int n_cond = 1;
    long long wa = 0;
    long long wb = 0;
    long long gap = 0;
    long long t = 0;
    long long h1 = 0;
    long long er1 = 0;
    long long h2 = 0;
    long long er2 = 0;

    bool operator<(const LineCacheKey& o) const {
        return std::tie(topo, n_cond, wa, wb, gap, t, h1, er1, h2, er2) <
               std::tie(o.topo, o.n_cond, o.wa, o.wb, o.gap, o.t, o.h1, o.er1, o.h2, o.er2);
    }
};

struct ViaCacheKey {
    long long drill = 0;
    long long plating = 0;
    long long pad = 0;
    long long height = 0;
    long long cu_t = 0;
    long long er = 0;
    bool top_pad = true;
    bool bot_pad = true;
    std::vector<std::tuple<long long, long long, long long>> planes;

    bool operator<(const ViaCacheKey& o) const {
        return std::tie(drill, plating, pad, height, cu_t, er, top_pad, bot_pad, planes) <
               std::tie(o.drill, o.plating, o.pad, o.height, o.cu_t, o.er, o.top_pad, o.bot_pad, o.planes);
    }
};

long long q10(double v) { return static_cast<long long>(std::llround(v * 10.0)); }
long long q100(double v) { return static_cast<long long>(std::llround(v * 100.0)); }

// Estimate perpendicular width of a filled zone polygon at chord midpoint.
double estimate_pour_width_um(const std::vector<Vec2>& poly_pts, Vec2 a, Vec2 b, double fallback_um) {
    const Vec2 ab = b - a;
    const double len = norm(ab);
    if (len <= kGeomEps || poly_pts.size() < 3) return std::max(fallback_um, 200.0);
    const Vec2 mid = (a + b) * 0.5;
    const Vec2 nrm{-ab.y / len, ab.x / len};
    double pos_hit = std::numeric_limits<double>::infinity();
    double neg_hit = std::numeric_limits<double>::infinity();
    const std::size_t n = poly_pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 c = poly_pts[i];
        const Vec2 d = poly_pts[(i + 1) % n];
        const Vec2 e = d - c;
        const double denom = cross(nrm, e);
        if (std::abs(denom) <= 1e-9) continue;
        const double s = cross(c - mid, e) / denom;
        const double u = cross(c - mid, nrm) / denom;
        if (u < -1e-6 || u > 1.0 + 1e-6) continue;
        if (s > 1e-6) pos_hit = std::min(pos_hit, s);
        if (s < -1e-6) neg_hit = std::min(neg_hit, -s);
    }
    if (std::isfinite(pos_hit) && std::isfinite(neg_hit)) {
        return std::clamp(pos_hit + neg_hit, std::max(fallback_um, 200.0), std::max(len + 2000.0, 2000.0));
    }
    return std::max(fallback_um, 500.0);
}

// ---------------------------------------------------------------------------
// Internal circuit graph for extraction and optional passive RC reduction
// ---------------------------------------------------------------------------

struct NetNode {
    std::string spice_name;
    std::string net_name;
    bool is_port = false;
    double c_gnd_f = 0.0;
};

struct NetBranch {
    std::size_t u = 0;
    std::size_t v = 0;
    std::string net_name;
    double r_ohm = 0.0;
    double r_dc_ohm = 0.0;
    double r_ac_ohm = 0.0;
    double l_h = 0.0;
    double length_um = 0.0;
    bool is_via = false;
    bool coupled = false;
    bool alive = true;
    std::string inductor_name;
};

// The sum of the series resistances bounds the effective resistance of any
// connected pair. Use the larger value for physical DC and the emitted deck.
double dc_bound(const std::vector<NetBranch>& branches) {
    double sum = 0.0;
    for (const auto& b : branches) {
        if (b.alive) sum += std::max(b.r_ohm, b.r_dc_ohm);
    }
    return sum;
}

using CapMap = std::map<std::pair<std::size_t, std::size_t>, double>;

std::string reduce_rc(std::vector<NetNode>& nodes, std::vector<NetBranch>& branches,
                      const CapMap& cc, const PexOptions& opt, PexReductionSummary& stats) {
    stats.r_path_max_ohm = opt.reduce_r_path_max_ohm;
    stats.dc_bound_before_ohm = dc_bound(branches);
    std::vector<std::set<std::size_t>> adj(nodes.size());
    std::vector<bool> fixed(nodes.size());
    std::set<std::string> keep;
    for (const auto& name : opt.reduce_protected_nodes) keep.insert(to_lower_ascii(name));
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        fixed[i] = node.is_port || keep.contains(to_lower_ascii(node.spice_name));
    }
    for (const auto& [pair, c] : cc) {
        if (!std::isfinite(c) || c < 0) return "Invalid coupling capacitance";
        fixed[pair.first] = fixed[pair.second] = true;
    }
    const auto connect = [&](std::size_t e) {
        adj[branches[e].u].insert(e);
        adj[branches[e].v].insert(e);
    };
    const auto remove_edge = [&](std::size_t e) {
        auto& b = branches[e];
        adj[b.u].erase(e);
        adj[b.v].erase(e);
        b.alive = false;
    };
    const auto valid = [](const NetBranch& b) {
        return b.r_ohm >= kMinEmittedROhm && std::isfinite(b.r_ohm) &&
               b.r_dc_ohm > 0 && std::isfinite(b.r_dc_ohm) &&
               b.r_ac_ohm > 0 && std::isfinite(b.r_ac_ohm) &&
               b.l_h >= 0 && std::isfinite(b.l_h);
    };
    for (std::size_t e = 0; e < branches.size(); ++e) {
        const auto& b = branches[e];
        if (!b.alive) continue;
        if (!valid(b)) return "Invalid passive branch before RC reduction";
        connect(e);
        if (b.coupled) fixed[b.u] = fixed[b.v] = true;
    }
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (!adj[i].empty()) keep.erase(to_lower_ascii(nodes[i].spice_name));
    }
    if (!keep.empty()) return "Unknown or disconnected protected PEX node: " + *keep.begin();

    // A. A unit port current sends at most one ampere through each
    // short. Charge each merge once, even across disjoint super-nodes.
    // A local limit alone would allow repeated losses along one chain.
    std::vector<double> cost(nodes.size());
    if (opt.reduce_r_path_max_ohm > 0 && opt.reduce_r_ohm > 0) {
        for (std::size_t e = 0; e < branches.size(); ++e) {
            const auto& b = branches[e];
            if (!b.alive || b.l_h > 0 || b.r_ohm >= opt.reduce_r_ohm ||
                (fixed[b.u] && fixed[b.v])) continue;
            const auto victim = fixed[b.v] ? b.u : b.v;
            const auto target = victim == b.u ? b.v : b.u;
            const double r = std::max(b.r_dc_ohm, b.r_ohm);
            const double merged = cost[target] + cost[victim] + r;
            const double loss = stats.dc_loss_bound_ohm + r;
            if (merged > opt.reduce_r_path_max_ohm || loss > opt.reduce_r_path_max_ohm) continue;

            remove_edge(e);
            while (!adj[victim].empty()) {
                const auto k = *adj[victim].begin();
                auto& edge = branches[k];
                remove_edge(k);
                if (edge.u == victim) edge.u = target;
                if (edge.v == victim) edge.v = target;
                if (edge.u != edge.v) {
                    edge.alive = true;
                    connect(k);
                }
            }
            nodes[target].c_gnd_f += std::exchange(nodes[victim].c_gnd_f, 0.0);
            cost[target] = merged;
            stats.worst_shorted_path_ohm = std::max(stats.worst_shorted_path_ohm, merged);
            stats.dc_loss_bound_ohm = loss;
            ++stats.nodes_merged;
        }
    }

    // B. Order the live stars by degree, local time constant and node ID.
    // Only the neighbours of the last eliminated node need a new key.
    using Key = std::tuple<std::size_t, double, std::size_t>;
    std::set<Key> pending;
    const auto key = [&](std::size_t i) -> std::optional<Key> {
        const auto d = adj[i].size();
        if (fixed[i] || d == 0 || d > opt.reduce_max_degree) return {};
        double g = 0;
        for (auto e : adj[i]) {
            const auto& b = branches[e];
            // Two series inductors can be summed. A general RL star
            // needs a frequency-dependent model and must stay intact.
            if (b.l_h > 0 && d != 2) return {};
            g += 1.0 / b.r_ohm;
        }
        const double tau = nodes[i].c_gnd_f / g;
        if (!(tau * 1e12 < opt.reduce_tau_ps && tau * (2 * kPi * opt.f_max_hz) < 1)) return {};
        return Key{d, tau, i};
    };
    if (opt.reduce_tau_ps > 0) {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (const auto k = key(i)) pending.insert(*k);
        }
    }
    while (!pending.empty()) {
        const auto [degree, tau, i] = *pending.begin();
        pending.erase(pending.begin());
        std::vector<NetBranch> arms;
        std::set<std::size_t> neighbours;
        double g = 0, g_dc = 0, g_ac = 0;
        for (auto e : adj[i]) {
            auto b = branches[e];
            if (b.v == i) std::swap(b.u, b.v);
            neighbours.insert(b.v);
            g += 1.0 / b.r_ohm;
            g_dc += 1.0 / b.r_dc_ohm;
            g_ac += 1.0 / b.r_ac_ohm;
            arms.push_back(std::move(b));
        }
        if (neighbours.size() != degree) continue;
        for (auto v : neighbours) {
            if (const auto k = key(v)) pending.erase(*k);
        }
        while (!adj[i].empty()) remove_edge(*adj[i].begin());

        // The DC Schur complement adds g_a*g_b/G to each pair.
        // The first-order row sums give C_i*g_a/G at each neighbour.
        // Keep parallel edges separate. Each star adds at most six edges.
        for (std::size_t a = 0; a < degree; ++a) {
            const auto& x = arms[a];
            nodes[x.v].c_gnd_f += nodes[i].c_gnd_f * ((1.0 / x.r_ohm) / g);
            for (std::size_t j = a + 1; j < degree; ++j) {
                const auto& y = arms[j];
                NetBranch fill;
                fill.u = x.v;
                fill.v = y.v;
                fill.net_name = x.net_name;
                if (degree == 2) {
                    fill.r_ohm = x.r_ohm + y.r_ohm;
                    fill.r_dc_ohm = x.r_dc_ohm + y.r_dc_ohm;
                    fill.r_ac_ohm = x.r_ac_ohm + y.r_ac_ohm;
                    fill.l_h = x.l_h + y.l_h;
                    fill.length_um = x.length_um + y.length_um;
                    fill.is_via = x.is_via || y.is_via;
                } else {
                    fill.r_ohm = x.r_ohm * g * y.r_ohm;
                    fill.r_dc_ohm = x.r_dc_ohm * g_dc * y.r_dc_ohm;
                    fill.r_ac_ohm = x.r_ac_ohm * g_ac * y.r_ac_ohm;
                }
                if (!valid(fill)) return "Invalid TICER branch";
                branches.push_back(std::move(fill));
                connect(branches.size() - 1);
            }
        }
        nodes[i].c_gnd_f = 0;
        ++stats.nodes_eliminated;
        stats.max_eliminated_degree = std::max(stats.max_eliminated_degree, degree);
        for (auto v : neighbours) {
            if (const auto k = key(v)) pending.insert(*k);
        }
    }
    stats.nodes_collapsed = stats.nodes_merged + stats.nodes_eliminated;
    stats.dc_bound_after_ohm = std::min(stats.dc_bound_before_ohm, dc_bound(branches));
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (!std::isfinite(nodes[i].c_gnd_f) || nodes[i].c_gnd_f < 0) return "Invalid reduced capacitance";
        if (fixed[i] && adj[i].empty() && nodes[i].c_gnd_f < kMinEmittedCF)
            return "RC reduction disconnected " + nodes[i].spice_name;
    }
    return {};
}

// Use one immutable deck for both runs. Item 635 normally rejects a
// change to any PEX byte. Identify this experiment by the ordered pair
// of circuit digests. Leave the independent port, stimulus, probe,
// solver and time checks intact.
std::string check_reduced_transient(const KiCadPcb& pcb, const PexOptions& opt, PexResult& result) {
    auto exact = opt;
    exact.reduce_r_ohm = exact.reduce_tau_ps = 0;
    exact.reduce_transient_deck.clear();
    const auto original = extract_pex(pcb, exact);
    if (!original.ok) return original.error;
    SpiceOptions settings;
    try {
        settings.pex = format_pex_spice_subckt(original);
        auto a = simulate_transient_record(opt.reduce_transient_deck, settings);
        settings.pex = format_pex_spice_subckt(result);
        auto b = simulate_transient_record(opt.reduce_transient_deck, settings);
        const auto pair = a.circuit + ":" + b.circuit;
        a.circuit = b.circuit = pair;
        auto& stats = result.reduction;
        stats.transient_limit_v = std::max(10e-6, 0.0005 * opt.reduce_full_scale_v);
        const auto comparison = transient_equivalence_check(
            a, b, {{}, stats.transient_limit_v, stats.transient_limit_v, {}});
        if (comparison.verdict != "pass") return "PEX transient " + comparison.verdict + ": " +
                                                  comparison.first_mismatch;
        for (const auto& [probe, error] : comparison.errors)
            stats.transient_peak_v = std::max(stats.transient_peak_v, error.peak_v);
        stats.transient_checked = true;
    } catch (const std::exception& e) {
        return std::string("PEX transient check failed: ") + e.what();
    }
    return {};
}

struct BranchCoupling {
    std::size_t branch_a = 0;
    std::size_t branch_b = 0;
    double k = 0.0;
    double m_h = 0.0;
};

}  // namespace

// ---------------------------------------------------------------------------
// Direct 2D quasi-TEM electrostatic Method of Moments solver
// ---------------------------------------------------------------------------

PexLinePulResult solve_pex_line_2d_mom(const PexLineCrossSection& xs,
                                       double f_hz,
                                       double sigma_s_m,
                                       bool skin_effect) {
    PexLinePulResult res;
    const std::size_t n_cond = xs.conductors.size();
    res.n_conductors = n_cond;

    auto fail = [&](std::string msg) {
        res.valid = false;
        res.error = std::move(msg);
        return res;
    };

    if (n_cond == 0 || n_cond > 8) return fail("conductor count must be between 1 and 8");
    if (!std::isfinite(xs.copper_thickness_um) || xs.copper_thickness_um < 0.0) {
        return fail("copper thickness must be non-negative");
    }
    if (!std::isfinite(xs.h1_um) || xs.h1_um <= 0.0) {
        return fail("dielectric height h1 must be positive");
    }
    if (!std::isfinite(xs.er1) || xs.er1 < 1.0) {
        return fail("dielectric er1 must be >= 1.0");
    }
    if (xs.topology == PexLineTopology::Stripline) {
        if (!std::isfinite(xs.h2_um) || xs.h2_um <= 0.0) {
            return fail("stripline upper height h2 must be positive");
        }
        if (!std::isfinite(xs.er2) || xs.er2 < 1.0) {
            return fail("stripline upper er2 must be >= 1.0");
        }
    }
    if (!std::isfinite(sigma_s_m) || sigma_s_m <= 0.0) {
        return fail("copper conductivity must be positive");
    }
    if (!std::isfinite(f_hz) || f_hz < 0.0) {
        return fail("frequency must be non-negative");
    }

    for (std::size_t k = 0; k < n_cond; ++k) {
        if (!std::isfinite(xs.conductors[k].width_um) || xs.conductors[k].width_um <= 0.0 ||
            !std::isfinite(xs.conductors[k].center_x_um)) {
            return fail("conductor width must be positive and coordinates finite");
        }
    }
    // Check that no two conductors overlap horizontally.
    for (std::size_t i = 0; i < n_cond; ++i) {
        for (std::size_t j = i + 1; j < n_cond; ++j) {
            const double sep = std::abs(xs.conductors[i].center_x_um - xs.conductors[j].center_x_um);
            const double min_sep = 0.5 * (xs.conductors[i].width_um + xs.conductors[j].width_um);
            if (sep <= min_sep + 1e-6) {
                return fail("parallel conductors overlap in cross section");
            }
        }
    }

    const double t = xs.copper_thickness_um;
    std::vector<BemPanel> panels;
    panels.reserve(n_cond * 26);
    const double y_base = (xs.topology == PexLineTopology::Isolated) ? std::max(xs.h1_um, 1600.0) : xs.h1_um;
    for (std::size_t k = 0; k < n_cond; ++k) {
        append_conductor_panels(xs.conductors[k].center_x_um, y_base, xs.conductors[k].width_um, t, k, panels);
    }
    const std::size_t m = panels.size();

    std::vector<double> c_diel;
    std::vector<double> c_air;

    if (xs.topology == PexLineTopology::Microstrip || xs.topology == PexLineTopology::Isolated) {
        const double h = y_base;
        auto build_ms_p = [&](double er_val) {
            const double kappa = (er_val - 1.0) / (er_val + 1.0);
            const int n_img = (std::abs(kappa) < 1e-9)
                                  ? 1
                                  : std::min(48, static_cast<int>(std::ceil(
                                                     std::log(1e-7) / std::log(std::max(std::abs(kappa), 1e-6)))) +
                                                     2);
            std::vector<double> p_mat(m * m, 0.0);
            for (std::size_t i = 0; i < m; ++i) {
                const auto& pi = panels[i];
                for (std::size_t j = 0; j < m; ++j) {
                    const auto& pj = panels[j];
                    const double log_dir = avg_log_dist_over_panel(pi.cx, pi.cy, pj);
                    double val = -log_dir;
                    if (std::abs(kappa) > 1e-12) {
                        const BemPanel pj_surf = mirror_panel_y(pj, h);
                        const double log_surf = avg_log_dist_over_panel(pi.cx, pi.cy, pj_surf);
                        val += kappa * log_surf;
                        double kn = 1.0 - kappa * kappa;
                        const double dx = pi.cx - pj.cx;
                        for (int n = 1; n <= n_img; ++n) {
                            const double dy = pi.cy + pj.cy + 2.0 * static_cast<double>(n - 1) * h;
                            val += kn * std::log(std::max(1e-12, std::hypot(dx, dy)));
                            kn *= -kappa;
                        }
                    } else {
                        const BemPanel pj_gnd = mirror_panel_y(pj, 0.0);
                        val += avg_log_dist_over_panel(pi.cx, pi.cy, pj_gnd);
                    }
                    p_mat[i * m + j] = val / (2.0 * kPi);
                }
            }
            return p_mat;
        };

        if (!solve_mom_capacitance_matrix(build_ms_p(xs.er1), panels, n_cond, c_diel) ||
            !solve_mom_capacitance_matrix(build_ms_p(1.0), panels, n_cond, c_air)) {
            return fail("2D microstrip MoM solve failed");
        }
    } else {
        // Stripline between y = 0 and y = b = h1 + t + h2.
        const double b = xs.h1_um + t + xs.h2_um;
        const double inv_b = kPi / b;
        std::vector<double> p_mat(m * m, 0.0);
        for (std::size_t i = 0; i < m; ++i) {
            const auto& pi = panels[i];
            for (std::size_t j = 0; j < m; ++j) {
                const auto& pj = panels[j];
                const double dx_raw = pi.cx - pj.cx;
                const double dy_raw = pi.cy - pj.cy;
                const double r_mid = std::hypot(dx_raw, dy_raw);
                const double dx_s = std::abs(dx_raw) * inv_b;
                if (dx_s > 28.0) {
                    p_mat[i * m + j] = 0.0;
                    continue;
                }
                const double log_dir = avg_log_dist_over_panel(pi.cx, pi.cy, pj);
                double smooth = 0.0;
                if (i == j || r_mid < 1e-12) {
                    const double den = std::max(1e-30, 1.0 - std::cos(2.0 * inv_b * pi.cy));
                    // Limit of [-1/(4*pi) * ln((cosh(dx*pi/b)-cos(dy*pi/b))/(cosh(dx*pi/b)-cos((y+y')*pi/b))) + 1/(2*pi)*ln(r)]
                    smooth = (-0.25 / kPi) * std::log(std::max(1e-30, 0.5 * inv_b * inv_b / den));
                    p_mat[i * m + j] = (-0.5 / kPi) * log_dir + smooth;
                } else if (r_mid < 3.0 * pj.length) {
                    const double ch = std::cosh(dx_s);
                    const double num = std::max(1e-30, ch - std::cos(dy_raw * inv_b));
                    const double den = std::max(1e-30, ch - std::cos((pi.cy + pj.cy) * inv_b));
                    const double g_mid = (-0.25 / kPi) * std::log(num / den);
                    smooth = g_mid + (0.5 / kPi) * std::log(r_mid);
                    p_mat[i * m + j] = (-0.5 / kPi) * log_dir + smooth;
                } else {
                    const double ch = std::cosh(dx_s);
                    const double num = std::max(1e-30, ch - std::cos(dy_raw * inv_b));
                    const double den = std::max(1e-30, ch - std::cos((pi.cy + pj.cy) * inv_b));
                    p_mat[i * m + j] = (-0.25 / kPi) * std::log(num / den);
                }
            }
        }
        if (!solve_mom_capacitance_matrix(p_mat, panels, n_cond, c_air)) {
            return fail("2D stripline MoM solve failed");
        }
        const double er_eff_sl = (xs.h1_um * xs.er1 + xs.h2_um * xs.er2) / (xs.h1_um + xs.h2_um);
        c_diel.resize(c_air.size());
        for (std::size_t idx = 0; idx < c_air.size(); ++idx) {
            c_diel[idx] = c_air[idx] * er_eff_sl;
        }
    }

    std::vector<double> c_air_inv;
    if (!invert_small_matrix(c_air, n_cond, c_air_inv)) {
        return fail("failed to invert air capacitance matrix");
    }
    std::vector<double> l_mat(n_cond * n_cond, 0.0);
    for (std::size_t i = 0; i < n_cond; ++i) {
        for (std::size_t j = 0; j < n_cond; ++j) {
            l_mat[i * n_cond + j] = kMu0 * kEps0 * c_air_inv[i * n_cond + j];
        }
    }
    for (std::size_t i = 0; i < n_cond; ++i) {
        for (std::size_t j = i + 1; j < n_cond; ++j) {
            const double avg = 0.5 * (l_mat[i * n_cond + j] + l_mat[j * n_cond + i]);
            l_mat[i * n_cond + j] = avg;
            l_mat[j * n_cond + i] = avg;
        }
    }

    res.c_matrix_f_per_m = std::move(c_diel);
    res.l_matrix_h_per_m = std::move(l_mat);
    res.r_dc_ohm_per_m.resize(n_cond, 0.0);
    res.r_ac_ohm_per_m.resize(n_cond, 0.0);
    res.z0_ohm.resize(n_cond, 0.0);
    res.er_eff.resize(n_cond, 1.0);

    const double t_eff_m = std::max(t, 1.0) * kUmToM;
    const double delta_m = (skin_effect && f_hz > 0.0)
                               ? (1.0 / std::sqrt(kPi * f_hz * kMu0 * sigma_s_m))
                               : std::numeric_limits<double>::infinity();
    const double rs_ohm = (skin_effect && f_hz > 0.0) ? (1.0 / (sigma_s_m * delta_m)) : 0.0;

    for (std::size_t k = 0; k < n_cond; ++k) {
        const double w_m = xs.conductors[k].width_um * kUmToM;
        const double r_dc = 1.0 / (sigma_s_m * w_m * t_eff_m);
        double r_ac = r_dc;
        if (skin_effect && f_hz > 0.0) {
            const double r_skin_tr = rs_ohm / (2.0 * (w_m + t_eff_m));
            double r_skin_gnd = 0.0;
            if (xs.topology == PexLineTopology::Microstrip) {
                r_skin_gnd = rs_ohm / (w_m + 2.0 * kPi * xs.h1_um * kUmToM);
            } else if (xs.topology == PexLineTopology::Stripline) {
                const double h_min_m = std::min(xs.h1_um, xs.h2_um) * kUmToM;
                r_skin_gnd = rs_ohm / (2.0 * (w_m + 2.0 * kPi * h_min_m));
            }
            const double r_tr_hf = std::hypot(r_dc, r_skin_tr);
            const double hf_blend = r_skin_tr / r_tr_hf;
            r_ac = r_tr_hf + r_skin_gnd * hf_blend;
        }
        res.r_dc_ohm_per_m[k] = r_dc;
        res.r_ac_ohm_per_m[k] = r_ac;
        const double c_kk = res.c_matrix_f_per_m[k * n_cond + k];
        const double l_kk = res.l_matrix_h_per_m[k * n_cond + k];
        res.z0_ohm[k] = (c_kk > 0.0 && l_kk > 0.0) ? std::sqrt(l_kk / c_kk) : 0.0;
        res.er_eff[k] = (c_air[k * n_cond + k] > 0.0) ? (c_kk / c_air[k * n_cond + k]) : 1.0;
    }

    if (n_cond == 2) {
        const double c11 = res.c_matrix_f_per_m[0];
        const double c12 = res.c_matrix_f_per_m[1];
        const double c22 = res.c_matrix_f_per_m[3];
        const double l11 = res.l_matrix_h_per_m[0];
        const double l12 = res.l_matrix_h_per_m[1];
        const double l22 = res.l_matrix_h_per_m[3];
        const double c_e = 0.5 * (c11 + c22) + c12;
        const double c_o = 0.5 * (c11 + c22) - c12;
        const double l_e = 0.5 * (l11 + l22) + l12;
        const double l_o = 0.5 * (l11 + l22) - l12;
        if (c_e > 0.0 && l_e > 0.0) res.z_even_ohm = std::sqrt(l_e / c_e);
        if (c_o > 0.0 && l_o > 0.0) {
            res.z_odd_ohm = std::sqrt(l_o / c_o);
            res.z_diff_ohm = 2.0 * res.z_odd_ohm;
        }
        const double kc = std::clamp(-c12 / std::sqrt(c11 * c22), 0.0, 0.999);
        const double kl = std::clamp(l12 / std::sqrt(l11 * l22), 0.0, 0.999);
        res.kb = 0.25 * (kc + kl);
    }

    res.valid = true;
    return res;
}

// ---------------------------------------------------------------------------
// Direct 2D axisymmetric (r, z) Laplace FVM solver + Grover via model
// ---------------------------------------------------------------------------

double pex_via_mutual_inductance_nh(double height_um, double pitch_um) {
    if (!std::isfinite(height_um) || height_um <= 0.0 || !std::isfinite(pitch_um) || pitch_um <= 0.0) {
        return 0.0;
    }
    const double h_mm = height_um * 1e-3;
    const double d_mm = pitch_um * 1e-3;
    const double hyp = std::hypot(h_mm, d_mm);
    // mu0 / (2 * pi) = 0.2 nH/mm.
    const double m_nh = 0.2 * (h_mm * std::log((h_mm + hyp) / d_mm) - hyp + d_mm);
    return std::max(0.0, m_nh);
}

PexViaResult solve_pex_via_axisymmetric(const PexViaGeometry& via,
                                        double f_hz,
                                        double sigma_s_m,
                                        bool skin_effect) {
    PexViaResult res;
    auto fail = [&](std::string msg) {
        res.valid = false;
        res.error = std::move(msg);
        return res;
    };

    if (!std::isfinite(via.drill_um) || via.drill_um <= 0.0 ||
        !std::isfinite(via.plating_um) || via.plating_um <= 0.0 ||
        !std::isfinite(via.pad_diameter_um) || via.pad_diameter_um <= 0.0 ||
        !std::isfinite(via.barrel_height_um) || via.barrel_height_um <= 0.0 ||
        !std::isfinite(via.er) || via.er < 1.0 ||
        !std::isfinite(sigma_s_m) || sigma_s_m <= 0.0 ||
        !std::isfinite(f_hz) || f_hz < 0.0) {
        return fail("invalid via geometry or material parameter");
    }

    // 1. Hollow plated barrel resistance (DC and skin effect).
    const double r_in_m = 0.5 * via.drill_um * kUmToM;
    const double t_p_m = via.plating_um * kUmToM;
    const double r_out_m = r_in_m + t_p_m;
    const double h_m = via.barrel_height_um * kUmToM;
    const double area_m2 = kPi * (r_out_m * r_out_m - r_in_m * r_in_m);
    res.r_dc_ohm = h_m / (sigma_s_m * area_m2);
    if (skin_effect && f_hz > 0.0) {
        const double delta_m = 1.0 / std::sqrt(kPi * f_hz * kMu0 * sigma_s_m);
        const double r_skin = h_m / (sigma_s_m * kPi * (r_in_m + r_out_m) * (1.6 * delta_m));
        res.r_ac_ohm = std::hypot(res.r_dc_ohm, r_skin);
    } else {
        res.r_ac_ohm = res.r_dc_ohm;
    }

    // 2. Finite-length hollow-cylinder Grover partial self-inductance (nH).
    const double h_mm = via.barrel_height_um * 1e-3;
    const double r_out_mm = r_out_m * 1e3;
    const double hyp = std::hypot(h_mm, r_out_mm);
    res.l_self_nh = std::max(1e-6, 0.2 * (h_mm * std::log((h_mm + hyp) / r_out_mm) - hyp + r_out_mm));

    // 3. Direct 2D axisymmetric (r, z) Laplace FVM capacitance solver.
    const double r_b = 0.5 * via.drill_um + via.plating_um;
    const double r_pad = std::max(r_b, 0.5 * via.pad_diameter_um);
    const double t_cu = std::max(via.outer_pad_thickness_um, 10.0);
    const double z_top_total = via.barrel_height_um + t_cu;
    const double z_air = std::max(800.0, 0.8 * z_top_total);

    double r_ref_scale = std::max(r_pad * 2.0, 500.0);
    std::vector<double> r_feats = {0.0, r_b, r_pad};
    std::vector<double> z_feats = {-z_air, 0.0, t_cu, z_top_total - t_cu, z_top_total, z_top_total + z_air};
    for (const auto& pc : via.planes) {
        const double r_anti = std::max(r_b + 40.0, 0.5 * pc.antipad_diameter_um);
        r_ref_scale = std::max(r_ref_scale, r_anti);
        r_feats.push_back(r_anti);
        const double zb = std::clamp(pc.z_bottom_um, t_cu, z_top_total - t_cu);
        const double zt = std::clamp(zb + std::max(pc.thickness_um, 10.0), zb + 10.0, z_top_total - t_cu);
        z_feats.push_back(zb);
        z_feats.push_back(zt);
    }
    const double r_max = std::max(5.5 * r_ref_scale, 3000.0);
    r_feats.push_back(r_max);

    const std::vector<double> rs = build_stretched_1d_grid(r_feats, 0.0, r_max, 25.0, 1.32, 26);
    const std::vector<double> zs = build_stretched_1d_grid(z_feats, -z_air, z_top_total + z_air, 25.0, 1.32, 34);
    const std::size_t nr = rs.size();
    const std::size_t nz = zs.size();
    if (nr < 4 || nz < 4) return fail("axisymmetric via grid degenerated");

    // Node numbering: keep the smaller axis as the inner index so matrix bandwidth = min(nr, nz).
    const bool r_inner = (nr <= nz);
    auto nid = [&](std::size_t ir, std::size_t iz) -> std::size_t {
        return r_inner ? (iz * nr + ir) : (ir * nz + iz);
    };
    const std::size_t n_total = nr * nz;
    const std::size_t bw = std::min(nr, nz) + 1;

    // Boundary classification: -1 = free, 0 = GND, 1 = signal via.
    std::vector<int> bc(n_total, -1);
    for (std::size_t iz = 0; iz < nz; ++iz) {
        bc[nid(nr - 1, iz)] = 0;
    }
    for (std::size_t ir = 0; ir < nr; ++ir) {
        bc[nid(ir, 0)] = 0;
        bc[nid(ir, nz - 1)] = 0;
    }

    constexpr double kTol = 1e-4;
    for (const auto& pc : via.planes) {
        const double r_anti = std::max(r_b + 40.0, 0.5 * pc.antipad_diameter_um);
        const double zb = std::clamp(pc.z_bottom_um, t_cu, z_top_total - t_cu);
        const double zt = std::clamp(zb + std::max(pc.thickness_um, 10.0), zb + 10.0, z_top_total - t_cu);
        for (std::size_t iz = 0; iz < nz; ++iz) {
            if (zs[iz] < zb - kTol || zs[iz] > zt + kTol) continue;
            for (std::size_t ir = 0; ir < nr; ++ir) {
                if (rs[ir] >= r_anti - kTol) bc[nid(ir, iz)] = 0;
            }
        }
    }

    // Signal via barrel and capture pads.
    for (std::size_t iz = 0; iz < nz; ++iz) {
        if (zs[iz] >= -kTol && zs[iz] <= z_top_total + kTol) {
            for (std::size_t ir = 0; ir < nr; ++ir) {
                if (rs[ir] <= r_b + kTol) bc[nid(ir, iz)] = 1;
            }
        }
        if (via.has_bottom_pad && zs[iz] >= -kTol && zs[iz] <= t_cu + kTol) {
            for (std::size_t ir = 0; ir < nr; ++ir) {
                if (rs[ir] <= r_pad + kTol) bc[nid(ir, iz)] = 1;
            }
        }
        if (via.has_top_pad && zs[iz] >= z_top_total - t_cu - kTol && zs[iz] <= z_top_total + kTol) {
            for (std::size_t ir = 0; ir < nr; ++ir) {
                if (rs[ir] <= r_pad + kTol) bc[nid(ir, iz)] = 1;
            }
        }
    }

    // Assemble full axisymmetric stiffness (in micrometres; scale by kUmToM * kEps0 at end).
    std::vector<std::vector<std::pair<std::size_t, double>>> a_full(n_total);
    auto add_sym = [&](std::size_t u, std::size_t v, double g) {
        a_full[u].push_back({u, g});
        a_full[v].push_back({v, g});
        a_full[u].push_back({v, -g});
        a_full[v].push_back({u, -g});
    };

    for (std::size_t iz = 0; iz + 1 < nz; ++iz) {
        const double z0 = zs[iz];
        const double z1 = zs[iz + 1];
        const double dz = z1 - z0;
        const double zmid = 0.5 * (z0 + z1);
        const double er_cell = (zmid >= 0.0 && zmid <= z_top_total) ? via.er : 1.0;
        for (std::size_t ir = 0; ir + 1 < nr; ++ir) {
            const double r0 = rs[ir];
            const double r1 = rs[ir + 1];
            const double dr = r1 - r0;
            const double rmid = 0.5 * (r0 + r1);
            const double gr = 2.0 * kPi * rmid * er_cell * (0.5 * dz / dr);
            const double gz_l = kPi * (rmid * rmid - r0 * r0) * er_cell / dz;
            const double gz_r = kPi * (r1 * r1 - rmid * rmid) * er_cell / dz;
            const std::size_t n00 = nid(ir, iz);
            const std::size_t n10 = nid(ir + 1, iz);
            const std::size_t n01 = nid(ir, iz + 1);
            const std::size_t n11 = nid(ir + 1, iz + 1);
            add_sym(n00, n10, gr);
            add_sym(n01, n11, gr);
            add_sym(n00, n01, gz_l);
            add_sym(n10, n11, gz_r);
        }
    }

    // Build Dirichlet-enforced banded system directly on all n_total nodes so node ordering
    // preserves the exact narrow bandwidth `bw`.
    std::vector<std::vector<std::pair<std::size_t, double>>> a_sys(n_total);
    std::vector<double> rhs(n_total, 0.0);
    for (std::size_t u = 0; u < n_total; ++u) {
        if (bc[u] >= 0) {
            a_sys[u].push_back({u, 1.0});
            rhs[u] = (bc[u] == 1) ? 1.0 : 0.0;
        } else {
            a_sys[u] = a_full[u];
        }
    }

    std::vector<double> phi;
    if (!solve_banded_linear(n_total, bw, a_sys, rhs, phi)) {
        return fail("axisymmetric via Laplace solve failed");
    }

    // Total charge on signal via = eps0 * kUmToM * sum_{u in via} (A_full * phi)_u.
    double q_dimless = 0.0;
    for (std::size_t u = 0; u < n_total; ++u) {
        if (bc[u] != 1) continue;
        for (const auto& [col, val] : a_full[u]) {
            q_dimless += val * phi[col];
        }
    }
    const double c_f = std::max(0.0, kEps0 * kUmToM * q_dimless);
    res.c_total_pf = c_f * 1e12;
    res.valid = true;
    return res;
}

// ---------------------------------------------------------------------------
// Full KiCad PCB parasitic extractor
// ---------------------------------------------------------------------------

PexResult extract_pex(const KiCadPcb& pcb, const PexOptions& options) {
    PexResult res;
    res.f_max_hz = options.f_max_hz;
    res.segments_per_wavelength = options.segments_per_wavelength;
    res.skin_effect = options.skin_effect;
    res.extract_coupling = options.extract_coupling;
    res.subckt_name = sanitize_spice_ident(options.subckt_name, "hyperroute_pex");

    auto fail = [&](std::string msg) {
        res.ok = false;
        res.error = std::move(msg);
        return res;
    };

    if (!std::isfinite(options.f_max_hz) || options.f_max_hz <= 0.0) {
        return fail("f_max_hz must be finite and positive");
    }
    if (!std::isfinite(options.segments_per_wavelength) || options.segments_per_wavelength < 2.0) {
        return fail("segments_per_wavelength must be >= 2");
    }
    if (!std::isfinite(options.min_segment_um) || options.min_segment_um <= 0.0) {
        return fail("min_segment_um must be positive");
    }
    if (!std::isfinite(options.copper_conductivity_s_m) || options.copper_conductivity_s_m <= 0.0) {
        return fail("copper_conductivity_s_m must be positive");
    }
    if (!std::isfinite(options.reduce_r_ohm) || options.reduce_r_ohm < 0.0 ||
        !std::isfinite(options.reduce_r_path_max_ohm) || options.reduce_r_path_max_ohm < 0.0 ||
        !std::isfinite(options.reduce_tau_ps) || options.reduce_tau_ps < 0.0) {
        return fail("RC reduction thresholds must be finite and non-negative");
    }

    if (options.reduce_max_degree < 1 || options.reduce_max_degree > 4)
        return fail("TICER degree must be from 1 to 4");
    if (!options.reduce_transient_deck.empty() &&
        (!(options.reduce_full_scale_v > 0) || !std::isfinite(options.reduce_full_scale_v) ||
         (options.reduce_tau_ps == 0 && options.reduce_r_ohm == 0)))
        return fail("A transient check needs RC reduction and a positive finite full scale");

    const std::vector<std::string> cu_layers = pcb.copper_layer_names();
    if (cu_layers.empty()) return fail("board has no copper layers");

    std::map<std::string, std::size_t> layer_to_idx;
    for (std::size_t i = 0; i < cu_layers.size(); ++i) layer_to_idx[cu_layers[i]] = i;

    // 1. Identify reference planes and build physical stackup layer contexts.
    const std::set<std::string> ref_nets = resolve_reference_nets(pcb, options.reference_nets);
    res.reference_nets.assign(ref_nets.begin(), ref_nets.end());

    std::vector<std::vector<const KiCadFilledPolygon*>> ref_polys(cu_layers.size());
    std::vector<double> ref_zone_clearance(cu_layers.size(), 200.0);
    std::vector<bool> layer_has_ref(cu_layers.size(), false);
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty() || !ref_nets.count(z.net_name)) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            const auto it = layer_to_idx.find(fp.layer);
            if (it == layer_to_idx.end()) continue;
            ref_polys[it->second].push_back(&fp);
            layer_has_ref[it->second] = true;
            if (z.clearance_um > 0.0) ref_zone_clearance[it->second] = z.clearance_um;
        }
    }

    // Check stackup completeness and compute layer Z coordinates.
    bool stackup_ok = pcb.stackup.has_stackup;
    std::vector<LayerPexContext> layer_ctx(cu_layers.size());
    double z_running_um = 0.0;
    for (std::size_t i = 0; i < cu_layers.size(); ++i) {
        auto& lc = layer_ctx[i];
        lc.name = cu_layers[i];
        lc.layer_idx = i;
        lc.has_ref_plane = layer_has_ref[i];
        const auto* cu = pcb.stackup.find_copper(cu_layers[i]);
        if (cu && cu->thickness_um && std::isfinite(*cu->thickness_um) && *cu->thickness_um > 0.0) {
            lc.copper_thickness_um = *cu->thickness_um;
        } else {
            lc.copper_thickness_um = options.default_copper_thickness_um;
            stackup_ok = false;
        }
        if (i > 0) {
            const DielectricSpan sp = resolve_dielectric_span(pcb, cu_layers, i - 1, i, options);
            if (!sp.from_stackup) stackup_ok = false;
            z_running_um += 0.5 * layer_ctx[i - 1].copper_thickness_um + sp.thickness_um + 0.5 * lc.copper_thickness_um;
        }
        lc.z_center_um = z_running_um;
    }
    res.stackup_complete = stackup_ok;

    // Resolve each copper layer's transmission-line topology against nearest reference plane(s).
    for (std::size_t i = 0; i < cu_layers.size(); ++i) {
        auto& lc = layer_ctx[i];
        std::optional<std::size_t> ref_above;
        for (std::size_t k = i; k-- > 0;) {
            if (layer_has_ref[k]) {
                ref_above = k;
                break;
            }
        }
        std::optional<std::size_t> ref_below;
        for (std::size_t k = i + 1; k < cu_layers.size(); ++k) {
            if (layer_has_ref[k]) {
                ref_below = k;
                break;
            }
        }
        if (ref_above && ref_below) {
            const DielectricSpan s1 = resolve_dielectric_span(pcb, cu_layers, *ref_above, i, options);
            const DielectricSpan s2 = resolve_dielectric_span(pcb, cu_layers, i, *ref_below, options);
            lc.topology = PexLineTopology::Stripline;
            lc.h1_um = s1.thickness_um;
            lc.er1 = s1.er;
            lc.h2_um = s2.thickness_um;
            lc.er2 = s2.er;
            lc.df = 0.5 * (s1.df + s2.df);
            lc.er_eff_approx = (lc.h1_um * lc.er1 + lc.h2_um * lc.er2) / (lc.h1_um + lc.h2_um);
        } else if (ref_above || ref_below) {
            const std::size_t ridx = ref_above ? *ref_above : *ref_below;
            const DielectricSpan s1 = resolve_dielectric_span(pcb, cu_layers, i, ridx, options);
            lc.topology = PexLineTopology::Microstrip;
            lc.h1_um = s1.thickness_um;
            lc.er1 = s1.er;
            lc.df = s1.df;
            lc.er_eff_approx = 0.5 * (lc.er1 + 1.0) + 0.5 * (lc.er1 - 1.0) / std::sqrt(1.0 + 12.0 * 0.5);
        } else {
            lc.topology = PexLineTopology::Isolated;
            lc.h1_um = pcb.stackup.board_thickness_um.value_or(1600.0);
            lc.er1 = options.default_er;
            lc.df = options.default_df;
            lc.er_eff_approx = 0.5 * (lc.er1 + 1.0);
        }
    }

    // Record explicit model assumptions.
    res.model_assumptions.push_back(
        "Transmission lines solved by 2D quasi-TEM electrostatic Method of Moments (MoM) with Chebyshev corner panels.");
    res.model_assumptions.push_back(
        "Plated via capacitance solved by 2D axisymmetric (r, z) Laplace finite-volume solver; via inductance by finite-length Grover hollow-cylinder formulas.");
    res.model_assumptions.push_back(
        "Copper conductivity sigma = " + fmt_sci(options.copper_conductivity_s_m) + " S/m; default via plating = " +
        fmt_fixed(options.default_via_plating_um, 1) + " um.");
    res.model_assumptions.push_back(
        "Frequency-bounded mesh partition <= lambda / " + fmt_fixed(options.segments_per_wavelength, 1) +
        " at f_max = " + fmt_fixed(options.f_max_hz * 1e-6, 3) + " MHz; skin effect = " +
        (options.skin_effect ? "on" : "off") + ".");
    if (!stackup_ok) {
        res.model_assumptions.push_back(
            "Incomplete or absent board stackup: fallback FR-4 assumptions used (t_cu=" +
            fmt_fixed(options.default_copper_thickness_um, 1) + " um, h=" +
            fmt_fixed(options.default_dielectric_um, 1) + " um, Dk=" + fmt_fixed(options.default_er, 2) + ").");
        res.warnings.push_back("board stackup is incomplete; fallback dielectric and copper thicknesses applied");
    }
    if (std::none_of(layer_has_ref.begin(), layer_has_ref.end(), [](bool v) { return v; })) {
        res.model_assumptions.push_back(
            "No filled reference plane detected: isolated-trace virtual return at board thickness assumed.");
        res.warnings.push_back("no filled reference plane found; isolated-trace return model used");
    }

    // 2. Select nets to extract (canonical sorted order).
    std::set<std::string> candidate_nets;
    for (const auto& s : pcb.segments) {
        if (!s.net_name.empty()) candidate_nets.insert(s.net_name);
    }
    for (const auto& a : pcb.arcs) {
        if (!a.net_name.empty()) candidate_nets.insert(a.net_name);
    }
    for (const auto& v : pcb.vias) {
        if (!v.net_name.empty()) candidate_nets.insert(v.net_name);
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (!p.net_name.empty() && p.pad_type != "np_thru_hole") candidate_nets.insert(p.net_name);
        }
    }

    std::set<std::string> selected_nets;
    for (const auto& net : candidate_nets) {
        if (!options.include_nets.empty()) {
            bool matched = false;
            for (const auto& pat : options.include_nets) {
                if (glob_match(pat, net)) {
                    matched = true;
                    break;
                }
            }
            if (matched) selected_nets.insert(net);
        } else {
            if (!ref_nets.count(net)) selected_nets.insert(net);
        }
    }

    if (selected_nets.empty()) {
        if (!options.reduce_transient_deck.empty() || !options.reduce_protected_nodes.empty())
            return fail("No PEX network to check");
        res.ok = true;
        res.warnings.push_back("no extractable nets matched selection");
        return res;
    }

    // 3. Collect pads and assign deterministic RefDes.Pin SPICE port names.
    struct PadInfo {
        std::string port_name;
        std::string ref;
        std::string pin;
        std::string net;
        std::vector<std::size_t> layers;
        Vec2 pos_um;
        double radius_um = 200.0;
        double drill_um = 0.0;
        double pad_diam_um = 400.0;
        bool is_thru = false;
    };

    std::vector<PadInfo> all_pads;
    std::vector<const KiCadFootprint*> sorted_fps;
    sorted_fps.reserve(pcb.footprints.size());
    for (const auto& fp : pcb.footprints) sorted_fps.push_back(&fp);
    std::sort(sorted_fps.begin(), sorted_fps.end(), [](const KiCadFootprint* a, const KiCadFootprint* b) {
        if (a->reference != b->reference) return a->reference < b->reference;
        if (a->position_um.x != b->position_um.x) return a->position_um.x < b->position_um.x;
        return a->position_um.y < b->position_um.y;
    });

    // Map lowercase port name -> net name to detect cross-net collisions while sharing same-net multi-pads.
    std::map<std::string, std::string> port_lower_to_net;
    std::map<std::string, std::string> port_lower_to_canonical;

    for (const KiCadFootprint* fp : sorted_fps) {
        std::vector<const KiCadPad*> fp_pads;
        for (const auto& pad : fp->pads) {
            if (pad.pad_type == "np_thru_hole" || !selected_nets.count(pad.net_name)) continue;
            fp_pads.push_back(&pad);
        }
        std::sort(fp_pads.begin(), fp_pads.end(), [](const KiCadPad* a, const KiCadPad* b) {
            if (a->pad_number != b->pad_number) return a->pad_number < b->pad_number;
            if (a->position_um.x != b->position_um.x) return a->position_um.x < b->position_um.x;
            return a->position_um.y < b->position_um.y;
        });

        std::size_t unnamed_idx = 0;
        for (const KiCadPad* pad : fp_pads) {
            std::vector<std::size_t> pad_layers;
            for (const auto& l : pad->copper_layers) {
                const auto it = layer_to_idx.find(l);
                if (it != layer_to_idx.end()) pad_layers.push_back(it->second);
            }
            if (pad_layers.empty()) continue;
            std::sort(pad_layers.begin(), pad_layers.end());
            pad_layers.erase(std::unique(pad_layers.begin(), pad_layers.end()), pad_layers.end());

            const std::string ref_tok = sanitize_spice_port_part(fp->reference, "U");
            const std::string pin_raw = pad->pad_number.empty() ? ("P" + std::to_string(++unnamed_idx)) : pad->pad_number;
            const std::string pin_tok = sanitize_spice_port_part(pin_raw, "1");
            std::string base = ref_tok + "." + pin_tok;
            std::string cand = base;
            std::string low = to_lower_ascii(cand);
            int suffix = 2;
            while (port_lower_to_net.count(low) && port_lower_to_net[low] != pad->net_name) {
                cand = base + "_" + std::to_string(suffix++);
                low = to_lower_ascii(cand);
            }
            if (!port_lower_to_net.count(low)) {
                port_lower_to_net[low] = pad->net_name;
                port_lower_to_canonical[low] = cand;
            } else {
                cand = port_lower_to_canonical[low];
            }

            PadInfo pi;
            pi.port_name = cand;
            pi.ref = fp->reference;
            pi.pin = pin_raw;
            pi.net = pad->net_name;
            pi.layers = std::move(pad_layers);
            pi.pos_um = pad->position_um;
            pi.pad_diam_um = std::max(pad->size_um.x, pad->size_um.y);
            pi.radius_um = 0.5 * std::max(pi.pad_diam_um, 100.0);
            pi.drill_um = pad->drill_um;
            pi.is_thru = (pad->pad_type == "thru_hole" && pi.layers.size() >= 2);
            all_pads.push_back(std::move(pi));
        }
    }

    // 4. Collect tracks, arcs, vias, and extracted-net pours.
    std::vector<RawSeg> raw_segs;
    raw_segs.reserve(pcb.segments.size() + pcb.arcs.size() * 8);
    for (const auto& s : pcb.segments) {
        if (!selected_nets.count(s.net_name)) continue;
        const auto it = layer_to_idx.find(s.layer);
        if (it == layer_to_idx.end()) continue;
        if (norm(s.end_um - s.start_um) <= kGeomEps || s.width_um <= kGeomEps) continue;
        raw_segs.push_back({s.net_name, it->second, s.start_um, s.end_um, s.width_um, false});
    }
    for (const auto& a : pcb.arcs) {
        if (!selected_nets.count(a.net_name)) continue;
        const auto it = layer_to_idx.find(a.layer);
        if (it == layer_to_idx.end()) continue;
        for (const auto& c : a.chords(false)) {
            if (norm(c.end_um - c.start_um) <= kGeomEps || c.width_um <= kGeomEps) continue;
            raw_segs.push_back({a.net_name, it->second, c.start_um, c.end_um, c.width_um, false});
        }
    }

    struct ViaInfo {
        std::string net;
        Vec2 pos_um;
        double size_um = 600.0;
        double drill_um = 300.0;
        std::vector<std::size_t> layers;
    };
    std::vector<ViaInfo> all_vias;
    for (const auto& v : pcb.vias) {
        if (!selected_nets.count(v.net_name)) continue;
        std::vector<std::size_t> vlayers;
        for (const auto& l : v.span_layers) {
            const auto it = layer_to_idx.find(l);
            if (it != layer_to_idx.end()) vlayers.push_back(it->second);
        }
        if (vlayers.size() < 2) continue;
        std::sort(vlayers.begin(), vlayers.end());
        vlayers.erase(std::unique(vlayers.begin(), vlayers.end()), vlayers.end());
        const double drill = (v.drill_um > 0.0) ? v.drill_um : std::max(150.0, 0.5 * v.size_um);
        all_vias.push_back({v.net_name, v.position_um, std::max(v.size_um, drill + 100.0), drill, std::move(vlayers)});
    }
    std::sort(all_vias.begin(), all_vias.end(), [](const ViaInfo& a, const ViaInfo& b) {
        if (a.net != b.net) return a.net < b.net;
        if (a.pos_um.x != b.pos_um.x) return a.pos_um.x < b.pos_um.x;
        return a.pos_um.y < b.pos_um.y;
    });

    // Add MST sheet chords for filled zones on non-reference extracted nets.
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || !selected_nets.count(z.net_name)) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            const auto it = layer_to_idx.find(fp.layer);
            if (it == layer_to_idx.end()) continue;
            const std::size_t li = it->second;
            const Shape poly_shape = Shape::polygon(fp.pts_um);

            std::vector<Vec2> contacts;
            for (const auto& p : all_pads) {
                if (p.net != z.net_name) continue;
                if (std::find(p.layers.begin(), p.layers.end(), li) == p.layers.end()) continue;
                if (point_in_shape(p.pos_um, poly_shape) || dist_point_shape(p.pos_um, poly_shape) <= p.radius_um + 50.0) {
                    contacts.push_back(p.pos_um);
                }
            }
            for (const auto& v : all_vias) {
                if (v.net != z.net_name) continue;
                if (std::find(v.layers.begin(), v.layers.end(), li) == v.layers.end()) continue;
                if (point_in_shape(v.pos_um, poly_shape) || dist_point_shape(v.pos_um, poly_shape) <= 0.5 * v.size_um + 50.0) {
                    contacts.push_back(v.pos_um);
                }
            }
            if (contacts.size() < 2) continue;
            std::sort(contacts.begin(), contacts.end(), [](Vec2 a, Vec2 b) {
                return std::tie(a.x, a.y) < std::tie(b.x, b.y);
            });
            contacts.erase(std::unique(contacts.begin(), contacts.end(),
                                       [](Vec2 a, Vec2 b) { return norm(a - b) <= kConnectTolUm; }),
                           contacts.end());
            if (contacts.size() < 2) continue;

            // Deterministic Prim MST across contacts inside this pour.
            const std::size_t nc = contacts.size();
            std::vector<bool> in_mst(nc, false);
            std::vector<double> best_d(nc, std::numeric_limits<double>::infinity());
            std::vector<std::size_t> parent(nc, 0);
            in_mst[0] = true;
            for (std::size_t k = 1; k < nc; ++k) best_d[k] = norm(contacts[k] - contacts[0]);
            for (std::size_t step = 1; step < nc; ++step) {
                std::size_t pick = nc;
                double dmin = std::numeric_limits<double>::infinity();
                for (std::size_t k = 0; k < nc; ++k) {
                    if (!in_mst[k] && best_d[k] < dmin) {
                        dmin = best_d[k];
                        pick = k;
                    }
                }
                if (pick == nc) break;
                in_mst[pick] = true;
                const Vec2 pa = contacts[parent[pick]];
                const Vec2 pb = contacts[pick];
                const double w_eff = estimate_pour_width_um(fp.pts_um, pa, pb, std::max(z.min_thickness_um, 200.0));
                raw_segs.push_back({z.net_name, li, pa, pb, w_eff, true});
                for (std::size_t k = 0; k < nc; ++k) {
                    if (in_mst[k]) continue;
                    const double d = norm(contacts[k] - contacts[pick]);
                    if (d < best_d[k]) {
                        best_d[k] = d;
                        parent[k] = pick;
                    }
                }
            }
        }
    }

    // Sort raw segments canonically for declaration-order independence.
    for (auto& rs : raw_segs) {
        if (std::tie(rs.b.x, rs.b.y) < std::tie(rs.a.x, rs.a.y)) std::swap(rs.a, rs.b);
    }
    std::sort(raw_segs.begin(), raw_segs.end(), [](const RawSeg& x, const RawSeg& y) {
        return std::tie(x.net, x.layer_idx, x.a.x, x.a.y, x.b.x, x.b.y, x.width_um) <
               std::tie(y.net, y.layer_idx, y.a.x, y.a.y, y.b.x, y.b.y, y.width_um);
    });

    // 5. Split segments at pad contacts, via contacts, and same-net intersections.
    std::vector<std::vector<double>> seg_ts(raw_segs.size());
    for (std::size_t i = 0; i < raw_segs.size(); ++i) {
        seg_ts[i] = {0.0, 1.0};
    }

    auto try_split_at_point = [&](std::size_t si, Vec2 pt, double tol) {
        const auto& s = raw_segs[si];
        const Vec2 ab = s.b - s.a;
        const double len2 = dot(ab, ab);
        if (len2 <= 1e-9) return;
        const double t = std::clamp(dot(pt - s.a, ab) / len2, 0.0, 1.0);
        const Vec2 foot = s.a + ab * t;
        if (norm(pt - foot) <= tol) seg_ts[si].push_back(t);
    };

    // Index raw segments by (net, layer_idx) for fast same-net splitting.
    std::map<std::pair<std::string, std::size_t>, std::vector<std::size_t>> segs_by_net_layer;
    for (std::size_t i = 0; i < raw_segs.size(); ++i) {
        segs_by_net_layer[{raw_segs[i].net, raw_segs[i].layer_idx}].push_back(i);
    }

    for (const auto& [nl_key, idxs] : segs_by_net_layer) {
        for (std::size_t a_pos = 0; a_pos < idxs.size(); ++a_pos) {
            const std::size_t i = idxs[a_pos];
            const auto& sa = raw_segs[i];
            for (std::size_t b_pos = a_pos + 1; b_pos < idxs.size(); ++b_pos) {
                const std::size_t j = idxs[b_pos];
                const auto& sb = raw_segs[j];
                const Vec2 da = sa.b - sa.a;
                const Vec2 db = sb.b - sb.a;
                const double denom = cross(da, db);
                if (std::abs(denom) > 1e-9) {
                    const double ta = cross(sb.a - sa.a, db) / denom;
                    const double tb = cross(sb.a - sa.a, da) / denom;
                    if (ta > 1e-4 && ta < 1.0 - 1e-4 && tb > 1e-4 && tb < 1.0 - 1e-4) {
                        seg_ts[i].push_back(ta);
                        seg_ts[j].push_back(tb);
                    }
                }
                const double tol = 0.5 * (sa.width_um + sb.width_um) + kConnectTolUm;
                try_split_at_point(i, sb.a, tol);
                try_split_at_point(i, sb.b, tol);
                try_split_at_point(j, sa.a, tol);
                try_split_at_point(j, sa.b, tol);
            }
        }
    }

    for (const auto& p : all_pads) {
        for (std::size_t li : p.layers) {
            const auto it = segs_by_net_layer.find({p.net, li});
            if (it == segs_by_net_layer.end()) continue;
            for (std::size_t si : it->second) {
                try_split_at_point(si, p.pos_um, 0.5 * raw_segs[si].width_um + p.radius_um + kConnectTolUm);
            }
        }
    }
    for (const auto& v : all_vias) {
        for (std::size_t li : v.layers) {
            const auto it = segs_by_net_layer.find({v.net, li});
            if (it == segs_by_net_layer.end()) continue;
            for (std::size_t si : it->second) {
                try_split_at_point(si, v.pos_um, 0.5 * raw_segs[si].width_um + 0.5 * v.size_um + kConnectTolUm);
            }
        }
    }

    std::vector<SplitSeg> topo_segs;
    for (std::size_t i = 0; i < raw_segs.size(); ++i) {
        auto& ts = seg_ts[i];
        std::sort(ts.begin(), ts.end());
        std::vector<double> uniq;
        for (double t : ts) {
            if (uniq.empty() || t - uniq.back() > 1e-5) uniq.push_back(t);
        }
        const auto& rs = raw_segs[i];
        for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
            const Vec2 p0 = rs.a + (rs.b - rs.a) * uniq[k];
            const Vec2 p1 = rs.a + (rs.b - rs.a) * uniq[k + 1];
            const Vec2 d = p1 - p0;
            const double len = norm(d);
            if (len <= 1e-3) continue;
            SplitSeg ss;
            ss.net = rs.net;
            ss.layer_idx = rs.layer_idx;
            ss.a = p0;
            ss.b = p1;
            ss.tangent = d * (1.0 / len);
            ss.normal = {-ss.tangent.y, ss.tangent.x};
            ss.length_um = len;
            ss.width_um = rs.width_um;
            ss.is_pour = rs.is_pour;
            const double r = 0.5 * rs.width_um;
            ss.bbox = {std::min(p0.x, p1.x) - r, std::min(p0.y, p1.y) - r,
                       std::max(p0.x, p1.x) + r, std::max(p0.y, p1.y) + r};
            topo_segs.push_back(std::move(ss));
        }
    }

    // 6. Detect same-layer parallel coupling intervals and split both partners at overlap boundaries.
    struct CoupleHit {
        std::size_t other_seg = 0;
        double u0 = 0.0;
        double u1 = 0.0;
        double gap_um = 0.0;
        double dir_sign = 1.0;
    };
    std::vector<std::vector<double>> coup_cuts(topo_segs.size());
    for (std::size_t i = 0; i < topo_segs.size(); ++i) coup_cuts[i] = {0.0, topo_segs[i].length_um};

    const double cos_par_tol = std::cos(5.0 * kPi / 180.0);
    if (options.extract_coupling && options.coupling_max_gap_um > 0.0) {
        std::vector<std::vector<std::size_t>> by_layer(cu_layers.size());
        for (std::size_t i = 0; i < topo_segs.size(); ++i) {
            if (!topo_segs[i].is_pour) by_layer[topo_segs[i].layer_idx].push_back(i);
        }
        for (std::size_t li = 0; li < cu_layers.size(); ++li) {
            const auto& idxs = by_layer[li];
            for (std::size_t a_k = 0; a_k < idxs.size(); ++a_k) {
                const std::size_t i = idxs[a_k];
                const auto& sa = topo_segs[i];
                const Box qbox = sa.bbox.inflated(options.coupling_max_gap_um + 10.0);
                for (std::size_t b_k = a_k + 1; b_k < idxs.size(); ++b_k) {
                    const std::size_t j = idxs[b_k];
                    const auto& sb = topo_segs[j];
                    if (sa.net == sb.net) continue;
                    if (sb.bbox.x1 < qbox.x0 || sb.bbox.x0 > qbox.x1 ||
                        sb.bbox.y1 < qbox.y0 || sb.bbox.y0 > qbox.y1) {
                        continue;
                    }
                    const double d_ang = dot(sa.tangent, sb.tangent);
                    if (std::abs(d_ang) < cos_par_tol) continue;

                    const double p0 = dot(sb.a - sa.a, sa.tangent);
                    const double p1 = dot(sb.b - sa.a, sa.tangent);
                    const double u0 = std::max(0.0, std::min(p0, p1));
                    const double u1 = std::min(sa.length_um, std::max(p0, p1));
                    if (u1 - u0 < 50.0) continue;

                    const double um = 0.5 * (u0 + u1);
                    const Vec2 pa_mid = sa.a + sa.tangent * um;
                    const double sb_t = std::clamp(dot(pa_mid - sb.a, sb.tangent), 0.0, sb.length_um);
                    const Vec2 pb_mid = sb.a + sb.tangent * sb_t;
                    const double cc = std::abs(dot(pb_mid - pa_mid, sa.normal));
                    const double gap = cc - 0.5 * (sa.width_um + sb.width_um);
                    if (gap <= 1e-3 || gap > options.coupling_max_gap_um) continue;

                    coup_cuts[i].push_back(u0);
                    coup_cuts[i].push_back(u1);

                    // Project overlap endpoints onto sb.
                    const Vec2 qa0 = sa.a + sa.tangent * u0;
                    const Vec2 qa1 = sa.a + sa.tangent * u1;
                    const double v0 = std::clamp(dot(qa0 - sb.a, sb.tangent), 0.0, sb.length_um);
                    const double v1 = std::clamp(dot(qa1 - sb.a, sb.tangent), 0.0, sb.length_um);
                    coup_cuts[j].push_back(std::min(v0, v1));
                    coup_cuts[j].push_back(std::max(v0, v1));
                }
            }
        }
    }

    // Emit aligned micro-segments after coupling boundary cuts.
    std::vector<SplitSeg> aligned_segs;
    for (std::size_t i = 0; i < topo_segs.size(); ++i) {
        auto& cs = coup_cuts[i];
        std::sort(cs.begin(), cs.end());
        std::vector<double> uniq;
        for (double c : cs) {
            if (uniq.empty() || c - uniq.back() > 1.0) uniq.push_back(c);
        }
        const auto& ts = topo_segs[i];
        for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
            const double len = uniq[k + 1] - uniq[k];
            if (len <= 1e-3) continue;
            SplitSeg sub = ts;
            sub.a = ts.a + ts.tangent * uniq[k];
            sub.b = ts.a + ts.tangent * uniq[k + 1];
            sub.length_um = len;
            const double r = 0.5 * sub.width_um;
            sub.bbox = {std::min(sub.a.x, sub.b.x) - r, std::min(sub.a.y, sub.b.y) - r,
                        std::max(sub.a.x, sub.b.x) + r, std::max(sub.a.y, sub.b.y) + r};
            aligned_segs.push_back(std::move(sub));
        }
    }

    // Match disjoint 1-to-1 closest parallel partners on aligned_segs so mutual coupling matrices
    // are guaranteed symmetric positive definite.
    struct PartnerMatch {
        std::size_t partner = std::numeric_limits<std::size_t>::max();
        double gap_um = std::numeric_limits<double>::infinity();
        double dir_sign = 1.0;
    };
    std::vector<PartnerMatch> matched(aligned_segs.size());
    if (options.extract_coupling && options.coupling_max_gap_um > 0.0) {
        struct CandPair {
            double gap = 0.0;
            std::size_t i = 0;
            std::size_t j = 0;
            double dir_sign = 1.0;
        };
        std::vector<CandPair> cands;
        for (std::size_t i = 0; i < aligned_segs.size(); ++i) {
            if (aligned_segs[i].is_pour) continue;
            const auto& sa = aligned_segs[i];
            const Box qbox = sa.bbox.inflated(options.coupling_max_gap_um + 10.0);
            for (std::size_t j = i + 1; j < aligned_segs.size(); ++j) {
                if (aligned_segs[j].is_pour) continue;
                const auto& sb = aligned_segs[j];
                if (sa.layer_idx != sb.layer_idx || sa.net == sb.net) continue;
                if (sb.bbox.x1 < qbox.x0 || sb.bbox.x0 > qbox.x1 ||
                    sb.bbox.y1 < qbox.y0 || sb.bbox.y0 > qbox.y1) {
                    continue;
                }
                const double d_ang = dot(sa.tangent, sb.tangent);
                if (std::abs(d_ang) < cos_par_tol) continue;
                const double p0 = dot(sb.a - sa.a, sa.tangent);
                const double p1 = dot(sb.b - sa.a, sa.tangent);
                const double ov = std::min(sa.length_um, std::max(p0, p1)) - std::max(0.0, std::min(p0, p1));
                const double max_len = std::max(sa.length_um, sb.length_um);
                if (ov < 0.85 * max_len || ov < 50.0) continue;

                const Vec2 mid_a = (sa.a + sa.b) * 0.5;
                const Vec2 mid_b = (sb.a + sb.b) * 0.5;
                const double cc = std::abs(dot(mid_b - mid_a, sa.normal));
                const double gap = cc - 0.5 * (sa.width_um + sb.width_um);
                if (gap <= 1e-3 || gap > options.coupling_max_gap_um) continue;
                cands.push_back({gap, i, j, d_ang >= 0.0 ? 1.0 : -1.0});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const CandPair& a, const CandPair& b) {
            return std::tie(a.gap, a.i, a.j) < std::tie(b.gap, b.i, b.j);
        });
        for (const auto& c : cands) {
            if (matched[c.i].partner == std::numeric_limits<std::size_t>::max() &&
                matched[c.j].partner == std::numeric_limits<std::size_t>::max()) {
                matched[c.i] = {c.j, c.gap, c.dir_sign};
                matched[c.j] = {c.i, c.gap, c.dir_sign};
            }
        }
    }

    // 7. Build deterministic circuit graph (nodes, branches, coupling caps, mutual K).
    std::vector<NetNode> nodes;
    std::vector<NetBranch> branches;
    std::vector<BranchCoupling> couplings;
    std::map<std::pair<std::size_t, std::size_t>, double> cc_map;

    auto add_cc = [&](std::size_t u, std::size_t v, double cf) {
        if (u == v || cf <= 0.0 || !std::isfinite(cf)) return;
        if (u > v) std::swap(u, v);
        cc_map[{u, v}] += cf;
    };

    // Map (net, layer_idx, qx, qy) -> node index (0.5 um grid).
    std::map<std::tuple<std::string, std::size_t, long long, long long>, std::size_t> pos_to_node;
    std::map<std::string, std::size_t> port_name_to_node;
    std::map<std::string, std::size_t> net_internal_seq;

    auto get_or_add_node = [&](const std::string& net, std::size_t li, Vec2 p) -> std::size_t {
        const long long qx = static_cast<long long>(std::llround(p.x * 2.0));
        const long long qy = static_cast<long long>(std::llround(p.y * 2.0));
        const auto key = std::make_tuple(net, li, qx, qy);
        auto it = pos_to_node.find(key);
        if (it != pos_to_node.end()) return it->second;
        const std::size_t id = nodes.size();
        pos_to_node.emplace(key, id);
        const std::size_t seq = ++net_internal_seq[net];
        const std::string net_tok = sanitize_spice_ident(net, "N");
        nodes.push_back({"n_" + net_tok + "_" + std::to_string(seq), net, false, 0.0});
        return id;
    };

    // Register all RefDes.Pin ports first.
    std::map<std::string, std::vector<std::size_t>> net_port_nodes;
    for (const auto& p : all_pads) {
        std::size_t port_node_id = 0;
        const std::string low = to_lower_ascii(p.port_name);
        auto pit = port_name_to_node.find(low);
        if (pit == port_name_to_node.end()) {
            port_node_id = nodes.size();
            port_name_to_node.emplace(low, port_node_id);
            nodes.push_back({p.port_name, p.net, true, 0.0});
            net_port_nodes[p.net].push_back(port_node_id);
            res.ports.push_back({p.port_name, p.ref, p.pin, p.net, cu_layers[p.layers.front()], p.pos_um});
        } else {
            port_node_id = pit->second;
        }
        // Bind the port position on its primary layer directly (or via a short contact resistor
        // if another port already owns that exact coordinate).
        const std::size_t primary_li = p.layers.front();
        const long long qx = static_cast<long long>(std::llround(p.pos_um.x * 2.0));
        const long long qy = static_cast<long long>(std::llround(p.pos_um.y * 2.0));
        const auto pkey = std::make_tuple(p.net, primary_li, qx, qy);
        if (!pos_to_node.count(pkey)) {
            pos_to_node.emplace(pkey, port_node_id);
        } else if (pos_to_node[pkey] != port_node_id) {
            branches.push_back({port_node_id, pos_to_node[pkey], p.net, 1e-4, 1e-4, 1e-4, 0.0, 0.0, false, false, true, {}});
        }
    }

    // 2D MoM cache.
    std::map<LineCacheKey, PexLinePulResult> line_cache;
    auto solve_line_cached = [&](const PexLineCrossSection& xs, double gap_um) -> const PexLinePulResult& {
        LineCacheKey k;
        k.topo = static_cast<int>(xs.topology);
        k.n_cond = static_cast<int>(xs.conductors.size());
        k.wa = q10(xs.conductors[0].width_um);
        k.wb = (xs.conductors.size() >= 2) ? q10(xs.conductors[1].width_um) : 0;
        k.gap = q10(gap_um);
        k.t = q10(xs.copper_thickness_um);
        k.h1 = q10(xs.h1_um);
        k.er1 = q100(xs.er1);
        k.h2 = q10(xs.h2_um);
        k.er2 = q100(xs.er2);
        auto it = line_cache.find(k);
        if (it != line_cache.end()) return it->second;
        auto [ins, ok] = line_cache.emplace(
            k, solve_pex_line_2d_mom(xs, options.f_max_hz, options.copper_conductivity_s_m, options.skin_effect));
        return ins->second;
    };

    // Maximum segment length per layer: <= lambda / segments_per_wavelength.
    auto max_seg_um_for_layer = [&](std::size_t li) -> double {
        const double er_eff = std::max(1.0, layer_ctx[li].er_eff_approx);
        const double lambda_um = (kC0 / (options.f_max_hz * std::sqrt(er_eff))) * 1e6;
        return std::max(options.min_segment_um, lambda_um / options.segments_per_wavelength);
    };

    // Emit track/pour sub-segments (uncoupled and 1-to-1 coupled pairs) with <= lambda/20 partitioning.
    std::vector<bool> emitted(aligned_segs.size(), false);
    for (std::size_t i = 0; i < aligned_segs.size(); ++i) {
        if (emitted[i]) continue;
        const auto& sa = aligned_segs[i];
        const auto& lc = layer_ctx[sa.layer_idx];
        const double l_max_um = max_seg_um_for_layer(sa.layer_idx);

        if (matched[i].partner != std::numeric_limits<std::size_t>::max()) {
            const std::size_t j = matched[i].partner;
            const auto& sb = aligned_segs[j];
            emitted[i] = true;
            emitted[j] = true;

            PexLineCrossSection xs;
            xs.topology = lc.topology;
            xs.copper_thickness_um = lc.copper_thickness_um;
            xs.h1_um = lc.h1_um;
            xs.er1 = lc.er1;
            xs.h2_um = lc.h2_um;
            xs.er2 = lc.er2;
            xs.df = lc.df;
            const double gap = matched[i].gap_um;
            xs.conductors = {
                {-0.5 * gap - 0.5 * sa.width_um, sa.width_um},
                {0.5 * gap + 0.5 * sb.width_um, sb.width_um},
            };
            const auto& pul = solve_line_cached(xs, gap);
            if (!pul.valid) continue;

            const double c11 = pul.c_matrix_f_per_m[0];
            const double c12 = pul.c_matrix_f_per_m[1];
            const double c22 = pul.c_matrix_f_per_m[3];
            const double cg_a_pul = std::max(0.0, c11 + c12);
            const double cg_b_pul = std::max(0.0, c22 + c12);
            const double cm_pul = std::max(0.0, -c12);
            const double l11 = pul.l_matrix_h_per_m[0];
            const double l12 = pul.l_matrix_h_per_m[1];
            const double l22 = pul.l_matrix_h_per_m[3];
            const double k_raw = (l11 > 0.0 && l22 > 0.0) ? (l12 / std::sqrt(l11 * l22)) : 0.0;
            const double k_val = std::clamp(k_raw, 0.0, kMaxEmittedK);

            const double eff_len = std::max(sa.length_um, sb.length_um);
            const int n_sub = std::max(1, static_cast<int>(std::ceil(eff_len / l_max_um)));
            const bool rev_b = (matched[i].dir_sign < 0.0);

            for (int s = 0; s < n_sub; ++s) {
                const double t0 = static_cast<double>(s) / static_cast<double>(n_sub);
                const double t1 = static_cast<double>(s + 1) / static_cast<double>(n_sub);
                const Vec2 a0 = sa.a + (sa.b - sa.a) * t0;
                const Vec2 a1 = sa.a + (sa.b - sa.a) * t1;
                const Vec2 b0 = rev_b ? (sb.b + (sb.a - sb.b) * t0) : (sb.a + (sb.b - sb.a) * t0);
                const Vec2 b1 = rev_b ? (sb.b + (sb.a - sb.b) * t1) : (sb.a + (sb.b - sb.a) * t1);

                const std::size_t na0 = get_or_add_node(sa.net, sa.layer_idx, a0);
                const std::size_t na1 = get_or_add_node(sa.net, sa.layer_idx, a1);
                const std::size_t nb0 = get_or_add_node(sb.net, sb.layer_idx, b0);
                const std::size_t nb1 = get_or_add_node(sb.net, sb.layer_idx, b1);

                const double len_a_um = norm(a1 - a0);
                const double len_b_um = norm(b1 - b0);
                const double len_a_m = len_a_um * kUmToM;
                const double len_b_m = len_b_um * kUmToM;
                const double len_m = 0.5 * (len_a_m + len_b_m);

                const double ra_dc = std::max(kMinEmittedROhm, pul.r_dc_ohm_per_m[0] * len_a_m);
                const double ra_ac = std::max(kMinEmittedROhm, pul.r_ac_ohm_per_m[0] * len_a_m);
                const double rb_dc = std::max(kMinEmittedROhm, pul.r_dc_ohm_per_m[1] * len_b_m);
                const double rb_ac = std::max(kMinEmittedROhm, pul.r_ac_ohm_per_m[1] * len_b_m);
                const double la_h = std::max(kMinEmittedLH, l11 * len_a_m);
                const double lb_h = std::max(kMinEmittedLH, l22 * len_b_m);

                const bool add_k = (k_val >= kMinEmittedK && na0 != na1 && nb0 != nb1);
                const std::size_t ba_idx = branches.size();
                if (na0 != na1) {
                    branches.push_back({na0, na1, sa.net, options.skin_effect ? ra_ac : ra_dc, ra_dc, ra_ac,
                                        la_h, len_a_um, false, add_k, true, {}});
                }
                const std::size_t bb_idx = branches.size();
                if (nb0 != nb1) {
                    branches.push_back({nb0, nb1, sb.net, options.skin_effect ? rb_ac : rb_dc, rb_dc, rb_ac,
                                        lb_h, len_b_um, false, add_k, true, {}});
                }
                if (add_k) {
                    couplings.push_back({ba_idx, bb_idx, k_val, k_val * std::sqrt(la_h * lb_h)});
                }

                // Pi-model shunt and mutual capacitances.
                nodes[na0].c_gnd_f += 0.5 * cg_a_pul * len_a_m;
                nodes[na1].c_gnd_f += 0.5 * cg_a_pul * len_a_m;
                nodes[nb0].c_gnd_f += 0.5 * cg_b_pul * len_b_m;
                nodes[nb1].c_gnd_f += 0.5 * cg_b_pul * len_b_m;
                add_cc(na0, nb0, 0.5 * cm_pul * len_m);
                add_cc(na1, nb1, 0.5 * cm_pul * len_m);
            }
        } else {
            emitted[i] = true;
            PexLineCrossSection xs;
            xs.topology = lc.topology;
            xs.copper_thickness_um = lc.copper_thickness_um;
            xs.h1_um = lc.h1_um;
            xs.er1 = lc.er1;
            xs.h2_um = lc.h2_um;
            xs.er2 = lc.er2;
            xs.df = lc.df;
            xs.conductors = {{0.0, sa.width_um}};
            const auto& pul = solve_line_cached(xs, 0.0);
            if (!pul.valid) continue;

            const double c_pul = pul.c_matrix_f_per_m[0];
            const double l_pul = pul.l_matrix_h_per_m[0];
            const int n_sub = std::max(1, static_cast<int>(std::ceil(sa.length_um / l_max_um)));
            for (int s = 0; s < n_sub; ++s) {
                const double t0 = static_cast<double>(s) / static_cast<double>(n_sub);
                const double t1 = static_cast<double>(s + 1) / static_cast<double>(n_sub);
                const Vec2 p0 = sa.a + (sa.b - sa.a) * t0;
                const Vec2 p1 = sa.a + (sa.b - sa.a) * t1;
                const std::size_t n0 = get_or_add_node(sa.net, sa.layer_idx, p0);
                const std::size_t n1 = get_or_add_node(sa.net, sa.layer_idx, p1);
                if (n0 == n1) continue;
                const double len_um = norm(p1 - p0);
                const double len_m = len_um * kUmToM;
                const double r_dc = std::max(kMinEmittedROhm, pul.r_dc_ohm_per_m[0] * len_m);
                const double r_ac = std::max(kMinEmittedROhm, pul.r_ac_ohm_per_m[0] * len_m);
                const double l_h = std::max(kMinEmittedLH, l_pul * len_m);
                branches.push_back({n0, n1, sa.net, options.skin_effect ? r_ac : r_dc, r_dc, r_ac,
                                    l_h, len_um, false, false, true, {}});
                nodes[n0].c_gnd_f += 0.5 * c_pul * len_m;
                nodes[n1].c_gnd_f += 0.5 * c_pul * len_m;
            }
        }
    }

    // 8. Extract plated vias and through-hole pad barrels with 2D axisymmetric Laplace C & Grover L.
    std::map<ViaCacheKey, PexViaResult> via_cache;
    auto solve_via_cached = [&](const PexViaGeometry& vg) -> const PexViaResult& {
        ViaCacheKey k;
        k.drill = q10(vg.drill_um);
        k.plating = q10(vg.plating_um);
        k.pad = q10(vg.pad_diameter_um);
        k.height = q10(vg.barrel_height_um);
        k.cu_t = q10(vg.outer_pad_thickness_um);
        k.er = q100(vg.er);
        k.top_pad = vg.has_top_pad;
        k.bot_pad = vg.has_bottom_pad;
        for (const auto& pc : vg.planes) {
            k.planes.emplace_back(q10(pc.z_bottom_um), q10(pc.thickness_um), q10(pc.antipad_diameter_um));
        }
        auto it = via_cache.find(k);
        if (it != via_cache.end()) return it->second;
        auto [ins, ok] = via_cache.emplace(
            k, solve_pex_via_axisymmetric(vg, options.f_max_hz, options.copper_conductivity_s_m, options.skin_effect));
        return ins->second;
    };

    auto measure_antipad_diam = [&](std::size_t li, Vec2 pos, double pad_diam_um) -> double {
        double best_dist = std::numeric_limits<double>::infinity();
        for (const auto* poly : ref_polys[li]) {
            if (point_in_polygon(pos, poly->pts_um)) {
                // Synthetic board without cutouts: fall back to pad + 2 * zone clearance.
                return pad_diam_um + 2.0 * ref_zone_clearance[li];
            }
            const double d = dist_point_polyline_closed(pos, poly->pts_um);
            best_dist = std::min(best_dist, d);
        }
        if (std::isfinite(best_dist)) {
            const double d_anti = 2.0 * best_dist;
            return std::clamp(d_anti, pad_diam_um + 100.0, pad_diam_um + 2000.0);
        }
        return pad_diam_um + 2.0 * ref_zone_clearance[li];
    };

    struct EmittedViaBranch {
        std::size_t branch_idx = 0;
        std::string net;
        Vec2 pos_um;
        double z_lo = 0.0;
        double z_hi = 0.0;
        double l_h = 0.0;
    };
    std::vector<EmittedViaBranch> emitted_vias;

    auto add_barrel_span = [&](const std::string& net, Vec2 pos, double drill_um, double pad_diam_um,
                               const std::vector<std::size_t>& span_layers) {
        if (span_layers.size() < 2) return;
        const std::size_t top_li = span_layers.front();
        const std::size_t bot_li = span_layers.back();
        const double z_top = layer_ctx[top_li].z_center_um;
        const double z_bot = layer_ctx[bot_li].z_center_um;
        const double total_h = std::max(50.0, z_bot - z_top);
        const DielectricSpan full_span = resolve_dielectric_span(pcb, cu_layers, top_li, bot_li, options);

        PexViaGeometry vg;
        vg.drill_um = std::max(50.0, drill_um);
        vg.plating_um = options.default_via_plating_um;
        vg.pad_diameter_um = std::max(pad_diam_um, vg.drill_um + 100.0);
        vg.barrel_height_um = total_h;
        vg.outer_pad_thickness_um = 0.5 * (layer_ctx[top_li].copper_thickness_um + layer_ctx[bot_li].copper_thickness_um);
        vg.er = full_span.er;
        vg.has_top_pad = true;
        vg.has_bottom_pad = true;

        for (std::size_t li = top_li; li <= bot_li; ++li) {
            if (!layer_has_ref[li]) continue;
            // Measure z from bottom of via span (bot_li) upwards.
            const double z_from_bot = std::max(0.0, z_bot - layer_ctx[li].z_center_um);
            const double t_pl = layer_ctx[li].copper_thickness_um;
            PexPlaneCut pc;
            pc.z_bottom_um = std::max(0.0, z_from_bot - 0.5 * t_pl);
            pc.thickness_um = t_pl;
            pc.antipad_diameter_um = measure_antipad_diam(li, pos, vg.pad_diameter_um);
            vg.planes.push_back(pc);
        }

        const auto& vres = solve_via_cached(vg);
        if (!vres.valid) return;

        // Collect copper layers where this via actually meets copper (plus endpoints) so unused
        // intermediate layers do not split the via unnecessarily.
        std::vector<std::size_t> active_layers;
        for (std::size_t li : span_layers) {
            const long long qx = static_cast<long long>(std::llround(pos.x * 2.0));
            const long long qy = static_cast<long long>(std::llround(pos.y * 2.0));
            const bool touched = pos_to_node.count(std::make_tuple(net, li, qx, qy)) > 0;
            if (li == top_li || li == bot_li || touched) {
                active_layers.push_back(li);
            }
        }
        if (active_layers.size() < 2) active_layers = {top_li, bot_li};

        // Distribute total via R, L, C proportionally across active sub-spans.
        for (std::size_t k = 0; k + 1 < active_layers.size(); ++k) {
            const std::size_t la = active_layers[k];
            const std::size_t lb = active_layers[k + 1];
            const double sub_h = std::max(10.0, layer_ctx[lb].z_center_um - layer_ctx[la].z_center_um);
            const double frac = sub_h / total_h;
            const std::size_t nu = get_or_add_node(net, la, pos);
            const std::size_t nv = get_or_add_node(net, lb, pos);
            if (nu == nv) continue;
            const double r_dc = std::max(kMinEmittedROhm, vres.r_dc_ohm * frac);
            const double r_ac = std::max(kMinEmittedROhm, vres.r_ac_ohm * frac);
            const double l_h = std::max(kMinEmittedLH, vres.l_self_nh * 1e-9 * frac);
            const double c_f = vres.c_total_pf * 1e-12 * frac;
            const std::size_t bidx = branches.size();
            branches.push_back({nu, nv, net, options.skin_effect ? r_ac : r_dc, r_dc, r_ac,
                                l_h, sub_h, true, false, true, {}});
            nodes[nu].c_gnd_f += 0.5 * c_f;
            nodes[nv].c_gnd_f += 0.5 * c_f;
            emitted_vias.push_back({bidx, net, pos, layer_ctx[la].z_center_um, layer_ctx[lb].z_center_um, l_h});
        }
    };

    for (const auto& v : all_vias) {
        add_barrel_span(v.net, v.pos_um, v.drill_um, v.size_um, v.layers);
    }
    for (const auto& p : all_pads) {
        if (p.is_thru && p.drill_um > 0.0) {
            add_barrel_span(p.net, p.pos_um, p.drill_um, p.pad_diam_um, p.layers);
        }
    }

    // Connect pads to nearby same-net nodes within their copper landing area (if pad center did not
    // coincide exactly with a track endpoint).
    const std::size_t base_node_count = nodes.size();
    std::map<std::pair<std::string, std::size_t>, std::vector<std::pair<Vec2, std::size_t>>> nodes_by_nl;
    for (const auto& [key, nid] : pos_to_node) {
        const auto& [net, li, qx, qy] = key;
        nodes_by_nl[{net, li}].push_back({{static_cast<double>(qx) * 0.5, static_cast<double>(qy) * 0.5}, nid});
    }
    (void)base_node_count;

    for (const auto& p : all_pads) {
        const std::size_t pnode = port_name_to_node.at(to_lower_ascii(p.port_name));
        for (std::size_t li : p.layers) {
            const auto it = nodes_by_nl.find({p.net, li});
            if (it == nodes_by_nl.end()) continue;
            for (const auto& [qpos, qnid] : it->second) {
                if (qnid == pnode) continue;
                const double d = norm(qpos - p.pos_um);
                if (d <= p.radius_um + kConnectTolUm) {
                    const double r_pad = std::max(kMinEmittedROhm, 1e-4);
                    branches.push_back({pnode, qnid, p.net, r_pad, r_pad, r_pad, 0.0, d, false, false, true, {}});
                }
            }
        }
    }

    for (const auto& v : all_vias) {
        const double vr = 0.5 * v.size_um + kConnectTolUm;
        for (std::size_t li : v.layers) {
            const std::size_t vnode = get_or_add_node(v.net, li, v.pos_um);
            const auto it = nodes_by_nl.find({v.net, li});
            if (it == nodes_by_nl.end()) continue;
            for (const auto& [qpos, qnid] : it->second) {
                if (qnid == vnode) continue;
                const double d = norm(qpos - v.pos_um);
                if (d <= vr) {
                    const double r_via_land = std::max(kMinEmittedROhm, 1e-4);
                    branches.push_back({vnode, qnid, v.net, r_via_land, r_via_land, r_via_land, 0.0, d,
                                        false, false, true, {}});
                }
            }
        }
    }

    // Via-to-via mutual partial inductance (with strict SPD guarantee per connected cluster).
    if (options.extract_coupling && options.via_coupling_max_dist_um > 0.0 && emitted_vias.size() >= 2) {
        struct ViaPair {
            std::size_t a = 0;
            std::size_t b = 0;
            double m_h = 0.0;
            double k = 0.0;
        };
        std::vector<ViaPair> vpairs;
        for (std::size_t i = 0; i < emitted_vias.size(); ++i) {
            for (std::size_t j = i + 1; j < emitted_vias.size(); ++j) {
                const auto& va = emitted_vias[i];
                const auto& vb = emitted_vias[j];
                if (va.net == vb.net) continue;
                const double dist = norm(va.pos_um - vb.pos_um);
                if (dist <= 50.0 || dist > options.via_coupling_max_dist_um) continue;
                const double ov_z = std::min(va.z_hi, vb.z_hi) - std::max(va.z_lo, vb.z_lo);
                if (ov_z <= 50.0) continue;
                const double m_nh = pex_via_mutual_inductance_nh(ov_z, dist);
                const double m_h = m_nh * 1e-9;
                const double denom = std::sqrt(va.l_h * vb.l_h);
                if (denom <= 0.0) continue;
                const double kv = m_h / denom;
                if (kv >= kMinEmittedK && kv < kMaxEmittedK) {
                    vpairs.push_back({i, j, m_h, kv});
                }
            }
        }
        // Build connected components of coupled vias and verify SPD before committing.
        std::vector<std::vector<std::size_t>> vadj(emitted_vias.size());
        for (std::size_t pi = 0; pi < vpairs.size(); ++pi) {
            vadj[vpairs[pi].a].push_back(pi);
            vadj[vpairs[pi].b].push_back(pi);
        }
        std::vector<bool> vis(emitted_vias.size(), false);
        for (std::size_t s = 0; s < emitted_vias.size(); ++s) {
            if (vis[s] || vadj[s].empty()) continue;
            std::vector<std::size_t> comp;
            std::set<std::size_t> comp_edges;
            std::queue<std::size_t> q;
            q.push(s);
            vis[s] = true;
            while (!q.empty()) {
                const std::size_t cur = q.front();
                q.pop();
                comp.push_back(cur);
                for (std::size_t ei : vadj[cur]) {
                    comp_edges.insert(ei);
                    const std::size_t nxt = (vpairs[ei].a == cur) ? vpairs[ei].b : vpairs[ei].a;
                    if (!vis[nxt]) {
                        vis[nxt] = true;
                        q.push(nxt);
                    }
                }
            }
            const std::size_t cn = comp.size();
            std::map<std::size_t, std::size_t> local_idx;
            for (std::size_t k = 0; k < cn; ++k) local_idx[comp[k]] = k;
            double scale = 1.0;
            bool spd = false;
            for (int tries = 0; tries < 20; ++tries) {
                std::vector<double> lmat(cn * cn, 0.0);
                for (std::size_t k = 0; k < cn; ++k) lmat[k * cn + k] = emitted_vias[comp[k]].l_h;
                for (std::size_t ei : comp_edges) {
                    const std::size_t la = local_idx[vpairs[ei].a];
                    const std::size_t lb = local_idx[vpairs[ei].b];
                    const double mv = vpairs[ei].m_h * scale;
                    lmat[la * cn + lb] = mv;
                    lmat[lb * cn + la] = mv;
                }
                if (is_symmetric_positive_definite(lmat, cn)) {
                    spd = true;
                    break;
                }
                scale *= 0.9;
            }
            if (spd) {
                for (std::size_t ei : comp_edges) {
                    const double kv = vpairs[ei].k * scale;
                    if (kv >= kMinEmittedK) {
                        const std::size_t ba = emitted_vias[vpairs[ei].a].branch_idx;
                        const std::size_t bb = emitted_vias[vpairs[ei].b].branch_idx;
                        branches[ba].coupled = true;
                        branches[bb].coupled = true;
                        couplings.push_back({ba, bb, kv, vpairs[ei].m_h * scale});
                    }
                }
            }
        }
    }

    // 9. Prune disconnected portless copper islands so SPICE never gets floating internal nodes.
    std::vector<std::vector<std::size_t>> node_branches(nodes.size());
    for (std::size_t bi = 0; bi < branches.size(); ++bi) {
        node_branches[branches[bi].u].push_back(bi);
        node_branches[branches[bi].v].push_back(bi);
    }
    std::vector<bool> node_reachable(nodes.size(), false);
    std::queue<std::size_t> bfs;
    for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
        if (nodes[ni].is_port) {
            node_reachable[ni] = true;
            bfs.push(ni);
        }
    }
    while (!bfs.empty()) {
        const std::size_t u = bfs.front();
        bfs.pop();
        for (std::size_t bi : node_branches[u]) {
            const auto& br = branches[bi];
            const std::size_t nxt = (br.u == u) ? br.v : br.u;
            if (!node_reachable[nxt]) {
                node_reachable[nxt] = true;
                bfs.push(nxt);
            }
        }
    }

    std::map<std::string, std::size_t> pruned_by_net;
    for (auto& br : branches) {
        if (!node_reachable[br.u] || !node_reachable[br.v]) {
            br.alive = false;
            ++pruned_by_net[br.net_name];
        }
    }
    for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
        if (!node_reachable[ni]) nodes[ni].c_gnd_f = 0.0;
    }
    for (auto it = cc_map.begin(); it != cc_map.end();) {
        if (!node_reachable[it->first.first] || !node_reachable[it->first.second]) {
            it = cc_map.erase(it);
        } else {
            ++it;
        }
    }

    // 10. Use the same RC model for the reference and the candidate.
    if (!options.extract_inductance) {
        for (auto& branch : branches) branch.l_h = 0;
        couplings.clear();
        res.model_assumptions.emplace_back("RC model. Inductance and mutual inductance are off.");
    }
    auto count_cap_stats = [&](std::size_t& n_r, std::size_t& n_c, std::size_t& n_cc, double& tot_c_pf) {
        n_r = 0;
        n_c = 0;
        n_cc = 0;
        double sum_f = 0.0;
        for (const auto& br : branches) {
            if (br.alive) ++n_r;
        }
        for (const auto& nd : nodes) {
            if (nd.c_gnd_f >= kMinEmittedCF) {
                ++n_c;
                sum_f += nd.c_gnd_f;
            }
        }
        for (const auto& [pair, cf] : cc_map) {
            if (cf >= kMinEmittedCF) {
                ++n_cc;
                sum_f += cf;
            }
        }
        tot_c_pf = sum_f * 1e12;
    };

    const bool do_reduce = (options.reduce_r_ohm > 0.0 || options.reduce_tau_ps > 0.0);
    res.reduction.enabled = do_reduce;
    res.reduction.r_threshold_ohm = options.reduce_r_ohm;
    res.reduction.tau_threshold_ps = options.reduce_tau_ps;
    count_cap_stats(res.reduction.r_before, res.reduction.c_before, res.reduction.cc_before,
                    res.reduction.total_c_before_pf);

    if (do_reduce) {
        auto error = reduce_rc(nodes, branches, cc_map, options, res.reduction);
        if (!error.empty()) return fail(std::move(error));
    }

    count_cap_stats(res.reduction.r_after, res.reduction.c_after, res.reduction.cc_after,
                    res.reduction.total_c_after_pf);

    if (do_reduce) {
        const double before = res.reduction.total_c_before_pf;
        const double after = res.reduction.total_c_after_pf;
        if (!std::isfinite(before) || !std::isfinite(after) || std::abs(after - before) > before * 1e-12)
            return fail("RC reduction changed total capacitance");
    }

    // 11. Emit final deterministic SPICE elements and per-net summaries.
    std::map<std::string, PexNetSummary> net_summaries;
    for (const auto& net : selected_nets) {
        PexNetSummary ns;
        ns.net_name = net;
        ns.port_count = net_port_nodes[net].size();
        ns.pruned_isolated_segments = pruned_by_net[net];
        net_summaries.emplace(net, std::move(ns));
    }

    std::size_t r_seq = 0;
    std::size_t l_seq = 0;
    std::size_t k_seq = 0;
    std::size_t c_seq = 0;
    std::size_t cc_seq = 0;

    for (std::size_t bi = 0; bi < branches.size(); ++bi) {
        auto& br = branches[bi];
        if (!br.alive || br.u == br.v) continue;
        auto& ns = net_summaries[br.net_name];
        if (br.is_via) ++ns.via_count;
        else ++ns.segment_count;
        ns.total_length_mm += br.length_um * 1e-3;
        ns.total_r_dc_ohm += br.r_dc_ohm;
        ns.total_r_ac_ohm += br.r_ac_ohm;
        ns.total_r_emitted_ohm += br.r_ohm;
        ns.total_l_nh += br.l_h * 1e9;

        const std::string& na = nodes[br.u].spice_name;
        const std::string& nb = nodes[br.v].spice_name;
        const double r_val = std::max(kMinEmittedROhm, br.r_ohm);
        if (br.l_h >= kMinEmittedLH) {
            const std::string mid = "nm_" + std::to_string(r_seq + 1);
            const std::string rname = "R" + std::to_string(++r_seq);
            const std::string lname = "L" + std::to_string(++l_seq);
            br.inductor_name = lname;
            res.resistors.push_back({rname, na, mid, br.net_name, r_val, br.r_dc_ohm, br.r_ac_ohm, br.is_via});
            res.inductors.push_back({lname, mid, nb, br.net_name, br.l_h, br.is_via});
        } else {
            const std::string rname = "R" + std::to_string(++r_seq);
            res.resistors.push_back({rname, na, nb, br.net_name, r_val, br.r_dc_ohm, br.r_ac_ohm, br.is_via});
        }
    }

    for (const auto& cp : couplings) {
        const auto& ba = branches[cp.branch_a];
        const auto& bb = branches[cp.branch_b];
        if (!ba.alive || !bb.alive || ba.inductor_name.empty() || bb.inductor_name.empty()) continue;
        if (std::abs(cp.k) < kMinEmittedK) continue;
        res.mutual_inductances.push_back(
            {"K" + std::to_string(++k_seq), ba.inductor_name, bb.inductor_name, cp.k, cp.m_h});
    }

    for (const auto& nd : nodes) {
        if (nd.c_gnd_f < kMinEmittedCF) continue;
        res.capacitors.push_back({"C" + std::to_string(++c_seq), nd.spice_name, "0", nd.c_gnd_f, false});
        net_summaries[nd.net_name].total_c_gnd_pf += nd.c_gnd_f * 1e12;
    }

    for (const auto& [pair, cf] : cc_map) {
        if (cf < kMinEmittedCF) continue;
        const auto& na = nodes[pair.first];
        const auto& nb = nodes[pair.second];
        if (na.spice_name == nb.spice_name) continue;
        res.capacitors.push_back({"CC" + std::to_string(++cc_seq), na.spice_name, nb.spice_name, cf, true});
        net_summaries[na.net_name].total_c_coupling_pf += cf * 1e12;
        if (nb.net_name != na.net_name) {
            net_summaries[nb.net_name].total_c_coupling_pf += cf * 1e12;
        }
    }

    for (auto& [name, ns] : net_summaries) {
        ns.total_c_pf = ns.total_c_gnd_pf + ns.total_c_coupling_pf;
        res.nets.push_back(std::move(ns));
    }

    if (!options.reduce_transient_deck.empty()) {
        auto error = check_reduced_transient(pcb, options, res);
        if (!error.empty()) {
            res = PexResult{};
            return fail(std::move(error));
        }
    }
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------------------
// Deterministic SPICE .subckt formatter
// ---------------------------------------------------------------------------

std::string format_pex_spice_subckt(const PexResult& result) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    std::size_t n_c_gnd = 0;
    std::size_t n_c_coup = 0;
    for (const auto& c : result.capacitors) {
        if (c.is_coupling) ++n_c_coup;
        else ++n_c_gnd;
    }

    o << "* HyperRoute Post-Layout Parasitic Extraction (PEX)\n";
    o << "* Subcircuit: " << result.subckt_name << "\n";
    o << "* f_max_mhz: " << fmt_fixed(result.f_max_hz * 1e-6, 3)
      << " | segments_per_lambda: " << fmt_fixed(result.segments_per_wavelength, 1)
      << " | skin_effect: " << (result.skin_effect ? "on" : "off")
      << " | coupling: " << (result.extract_coupling ? "on" : "off")
      << " | reduction: " << (result.reduction.enabled ? "on" : "off") << "\n";
    o << "* Ports: " << result.ports.size()
      << " | Elements: R=" << result.resistors.size()
      << " L=" << result.inductors.size()
      << " K=" << result.mutual_inductances.size()
      << " C=" << n_c_gnd
      << " CC=" << n_c_coup << "\n";

    // Wrap .subckt port list cleanly at 78 characters using SPICE continuation lines (`+ `).
    o << ".subckt " << result.subckt_name;
    std::size_t col = 8 + result.subckt_name.size();
    for (const auto& p : result.ports) {
        if (col + 1 + p.port_name.size() > 78 && col > 2) {
            o << "\n+ " << p.port_name;
            col = 2 + p.port_name.size();
        } else {
            o << ' ' << p.port_name;
            col += 1 + p.port_name.size();
        }
    }
    o << "\n";

    // Keep the original deck format unless the caller requests reduction.
    // Round-trip each reduced element so a print step cannot consume the error budget.
    const int digits = result.reduction.enabled ? std::numeric_limits<double>::max_digits10 - 1 : 6;
    for (const auto& r : result.resistors) {
        o << r.name << ' ' << r.node_a << ' ' << r.node_b << ' ' << fmt_sci(r.r_ohm, digits) << "\n";
    }
    for (const auto& l : result.inductors) {
        o << l.name << ' ' << l.node_a << ' ' << l.node_b << ' ' << fmt_sci(l.l_h, digits) << "\n";
    }
    for (const auto& c : result.capacitors) {
        if (!c.is_coupling) {
            o << c.name << ' ' << c.node_a << ' ' << c.node_b << ' ' << fmt_sci(c.c_f, digits) << "\n";
        }
    }
    for (const auto& c : result.capacitors) {
        if (c.is_coupling) {
            o << c.name << ' ' << c.node_a << ' ' << c.node_b << ' ' << fmt_sci(c.c_f, digits) << "\n";
        }
    }
    for (const auto& k : result.mutual_inductances) {
        o << k.name << ' ' << k.inductor_a << ' ' << k.inductor_b << ' ' << fmt_fixed(k.k, 6) << "\n";
    }
    o << ".ends " << result.subckt_name << "\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Deterministic schema_version=1 JSON manifest formatter
// ---------------------------------------------------------------------------

std::string format_pex_manifest_json(const PexResult& result) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    std::size_t n_c_gnd = 0;
    std::size_t n_c_coup = 0;
    for (const auto& c : result.capacitors) {
        if (c.is_coupling) ++n_c_coup;
        else ++n_c_gnd;
    }

    o << "{\n";
    o << "  \"schema_version\": 1,\n";
    o << "  \"ok\": " << (result.ok ? "true" : "false") << ",\n";
    o << "  \"error\": " << (result.error.empty() ? "null" : json_escape(result.error)) << ",\n";
    o << "  \"subckt_name\": " << json_escape(result.subckt_name) << ",\n";
    o << "  \"f_max_hz\": " << json_num(result.f_max_hz, 3) << ",\n";
    o << "  \"f_max_mhz\": " << json_num(result.f_max_hz * 1e-6, 6) << ",\n";
    o << "  \"segments_per_wavelength\": " << json_num(result.segments_per_wavelength, 3) << ",\n";
    o << "  \"skin_effect\": " << (result.skin_effect ? "true" : "false") << ",\n";
    o << "  \"extract_coupling\": " << (result.extract_coupling ? "true" : "false") << ",\n";
    o << "  \"stackup_complete\": " << (result.stackup_complete ? "true" : "false") << ",\n";

    o << "  \"counts\": {\n";
    o << "    \"ports\": " << result.ports.size() << ",\n";
    o << "    \"nets\": " << result.nets.size() << ",\n";
    o << "    \"resistors\": " << result.resistors.size() << ",\n";
    o << "    \"inductors\": " << result.inductors.size() << ",\n";
    o << "    \"mutual_inductances\": " << result.mutual_inductances.size() << ",\n";
    o << "    \"ground_capacitors\": " << n_c_gnd << ",\n";
    o << "    \"coupling_capacitors\": " << n_c_coup << "\n";
    o << "  },\n";

    o << "  \"reduction\": {\n";
    o << "    \"enabled\": " << (result.reduction.enabled ? "true" : "false") << ",\n";
    o << "    \"r_threshold_ohm\": " << json_num(result.reduction.r_threshold_ohm, 6) << ",\n";
    o << "    \"tau_threshold_ps\": " << json_num(result.reduction.tau_threshold_ps, 6) << ",\n";
    o << "    \"nodes_collapsed\": " << result.reduction.nodes_collapsed << ",\n";
    if (result.reduction.enabled) {
        const auto& r = result.reduction;
        o << std::setprecision(17)
          << "    \"nodes_merged\": " << r.nodes_merged << ",\n"
          << "    \"nodes_eliminated\": " << r.nodes_eliminated << ",\n"
          << "    \"max_eliminated_degree\": " << r.max_eliminated_degree << ",\n"
          << "    \"r_path_max_ohm\": " << r.r_path_max_ohm << ",\n"
          << "    \"worst_shorted_path_ohm\": " << r.worst_shorted_path_ohm << ",\n"
          << "    \"dc_loss_bound_ohm\": " << r.dc_loss_bound_ohm << ",\n"
          << "    \"dc_bound_before_ohm\": " << r.dc_bound_before_ohm << ",\n"
          << "    \"dc_bound_after_ohm\": " << r.dc_bound_after_ohm << ",\n"
          << "    \"transient_checked\": " << (r.transient_checked ? "true" : "false") << ",\n"
          << "    \"transient_limit_v\": " << r.transient_limit_v << ",\n"
          << "    \"transient_peak_v\": " << r.transient_peak_v << ",\n";
    }
    o << "    \"r_before\": " << result.reduction.r_before << ",\n";
    o << "    \"r_after\": " << result.reduction.r_after << ",\n";
    o << "    \"c_before\": " << result.reduction.c_before << ",\n";
    o << "    \"c_after\": " << result.reduction.c_after << ",\n";
    o << "    \"cc_before\": " << result.reduction.cc_before << ",\n";
    o << "    \"cc_after\": " << result.reduction.cc_after << ",\n";
    o << "    \"total_c_before_pf\": " << json_num(result.reduction.total_c_before_pf, 6) << ",\n";
    o << "    \"total_c_after_pf\": " << json_num(result.reduction.total_c_after_pf, 6) << "\n";
    o << "  },\n";

    o << "  \"reference_nets\": [";
    for (std::size_t i = 0; i < result.reference_nets.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(result.reference_nets[i]);
    }
    o << "],\n";

    o << "  \"model_assumptions\": [";
    for (std::size_t i = 0; i < result.model_assumptions.size(); ++i) {
        o << (i == 0 ? "\n    " : ",\n    ") << json_escape(result.model_assumptions[i]);
    }
    if (!result.model_assumptions.empty()) o << "\n  ";
    o << "],\n";

    o << "  \"warnings\": [";
    for (std::size_t i = 0; i < result.warnings.size(); ++i) {
        o << (i == 0 ? "\n    " : ",\n    ") << json_escape(result.warnings[i]);
    }
    if (!result.warnings.empty()) o << "\n  ";
    o << "],\n";

    o << "  \"ports\": [";
    for (std::size_t i = 0; i < result.ports.size(); ++i) {
        const auto& p = result.ports[i];
        o << (i == 0 ? "\n    " : ",\n    ") << "{"
          << "\"port_name\": " << json_escape(p.port_name)
          << ", \"refdes\": " << json_escape(p.footprint_ref)
          << ", \"pin\": " << json_escape(p.pad_number)
          << ", \"net\": " << json_escape(p.net_name)
          << ", \"layer\": " << json_escape(p.layer)
          << ", \"x_mm\": " << json_num(p.position_um.x * 1e-3, 4)
          << ", \"y_mm\": " << json_num(p.position_um.y * 1e-3, 4)
          << "}";
    }
    if (!result.ports.empty()) o << "\n  ";
    o << "],\n";

    o << "  \"nets\": [";
    for (std::size_t i = 0; i < result.nets.size(); ++i) {
        const auto& n = result.nets[i];
        o << (i == 0 ? "\n    " : ",\n    ") << "{"
          << "\"net\": " << json_escape(n.net_name)
          << ", \"port_count\": " << n.port_count
          << ", \"segment_count\": " << n.segment_count
          << ", \"via_count\": " << n.via_count
          << ", \"pruned_isolated_segments\": " << n.pruned_isolated_segments
          << ", \"total_length_mm\": " << json_num(n.total_length_mm, 4)
          << ", \"total_r_dc_ohm\": " << json_num(n.total_r_dc_ohm, 6)
          << ", \"total_r_ac_ohm\": " << json_num(n.total_r_ac_ohm, 6)
          << ", \"total_r_emitted_ohm\": " << json_num(n.total_r_emitted_ohm, 6)
          << ", \"total_l_nh\": " << json_num(n.total_l_nh, 6)
          << ", \"total_c_gnd_pf\": " << json_num(n.total_c_gnd_pf, 6)
          << ", \"total_c_coupling_pf\": " << json_num(n.total_c_coupling_pf, 6)
          << ", \"total_c_pf\": " << json_num(n.total_c_pf, 6)
          << "}";
    }
    if (!result.nets.empty()) o << "\n  ";
    o << "]\n";
    o << "}\n";
    return o.str();
}

}  // namespace kr
