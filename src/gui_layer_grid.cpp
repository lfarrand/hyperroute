// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_layer_grid.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <utility>

#include "board_shapes.hpp"
#include "kr/kicad_pcb.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

constexpr double kEpsCoord = 1e-6;
constexpr double kEpsArea = 1e-11;

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'a' && ch <= 'z') out.push_back(static_cast<char>(ch - 'a' + 'A'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
}

std::string_view net_leaf_name(std::string_view net_name) {
    const std::size_t slash = net_name.find_last_of('/');
    if (slash != std::string_view::npos && slash + 1 < net_name.size()) {
        return net_name.substr(slash + 1);
    }
    return net_name;
}

std::vector<std::string> split_net_tokens(std::string_view leaf_upper) {
    std::vector<std::string> tokens;
    std::string cur;
    for (std::size_t i = 0; i < leaf_upper.size(); ++i) {
        const char ch = leaf_upper[i];
        const bool is_alnum = (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        const bool is_decimal_dot =
            (ch == '.') && !cur.empty() && std::isdigit(static_cast<unsigned char>(cur.back())) &&
            (i + 1 < leaf_upper.size()) && std::isdigit(static_cast<unsigned char>(leaf_upper[i + 1]));
        const bool is_leading_sign =
            (ch == '+' || ch == '-') && cur.empty() && (i + 1 < leaf_upper.size()) &&
            std::isdigit(static_cast<unsigned char>(leaf_upper[i + 1]));
        if (is_alnum || is_decimal_dot || is_leading_sign) {
            cur.push_back(ch);
        } else {
            if (!cur.empty()) {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
        }
    }
    if (!cur.empty()) tokens.push_back(std::move(cur));
    return tokens;
}

bool is_ground_token(std::string_view tok) {
    if (tok == "GND" || tok == "AGND" || tok == "DGND" || tok == "PGND" || tok == "SGND" ||
        tok == "CGND" || tok == "EGND" || tok == "FGND" || tok == "VGND" || tok == "GNDA" ||
        tok == "GNDD" || tok == "GNDP" || tok == "GNDREF" || tok == "VSS" || tok == "AVSS" ||
        tok == "DVSS" || tok == "PVSS" || tok == "0V" || tok == "EARTH" || tok == "CHASSIS" ||
        tok == "SHIELD") {
        return true;
    }
    // Numbered ground domains such as GND1, PGND2, VSS0
    auto prefix_plus_digits = [&](std::string_view pfx) {
        if (tok.size() <= pfx.size() || tok.substr(0, pfx.size()) != pfx) return false;
        for (std::size_t i = pfx.size(); i < tok.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(tok[i]))) return false;
        }
        return true;
    };
    return prefix_plus_digits("GND") || prefix_plus_digits("PGND") || prefix_plus_digits("AGND") ||
           prefix_plus_digits("DGND") || prefix_plus_digits("VSS");
}

bool is_power_keyword_token(std::string_view tok) {
    if (tok == "VCC" || tok == "VDD" || tok == "VBUS" || tok == "VSYS" || tok == "VBAT" ||
        tok == "BATT" || tok == "VIN" || tok == "VOUT" || tok == "AVDD" || tok == "DVDD" ||
        tok == "PVDD" || tok == "AVCC" || tok == "DVCC" || tok == "VDDIO" || tok == "VCORE" ||
        tok == "VREG" || tok == "VPWR" || tok == "VMAIN" || tok == "VAUX" || tok == "PWR" ||
        tok == "POWER" || tok == "VMOT" || tok == "VCCA" || tok == "VCCD" || tok == "VDDQ" ||
        tok == "VPP" || tok == "VEE" || tok == "VNEG" || tok == "VPOS" || tok == "VCCINT" ||
        tok == "VCCAUX" || tok == "VCCIO" || tok == "VCCBRAM") {
        return true;
    }
    auto prefix_plus_digits = [&](std::string_view pfx) {
        if (tok.size() <= pfx.size() || tok.substr(0, pfx.size()) != pfx) return false;
        for (std::size_t i = pfx.size(); i < tok.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(tok[i]))) return false;
        }
        return true;
    };
    return prefix_plus_digits("VCC") || prefix_plus_digits("VDD") || prefix_plus_digits("VBUS") ||
           prefix_plus_digits("VSYS") || prefix_plus_digits("VBAT") || prefix_plus_digits("VIN") ||
           prefix_plus_digits("VOUT") || prefix_plus_digits("PWR");
}

bool parse_voltage_token(std::string_view raw_tok, double& out_volts) {
    if (raw_tok.empty()) return false;
    bool neg = false;
    std::string_view t = raw_tok;
    if (t.front() == '+') {
        t.remove_prefix(1);
    } else if (t.front() == '-') {
        neg = true;
        t.remove_prefix(1);
    }
    if (t.empty()) return false;

    // Strip optional rail prefix directly attached to digits (e.g. P3V3, V3P3, VDD3V3, VCC5V).
    bool had_v_prefix = false;
    if (t.size() > 3 && (t.substr(0, 3) == "VDD" || t.substr(0, 3) == "VCC") &&
        std::isdigit(static_cast<unsigned char>(t[3]))) {
        t.remove_prefix(3);
    } else if (t.size() > 1 && (t.front() == 'P' || t.front() == 'V') &&
               std::isdigit(static_cast<unsigned char>(t[1]))) {
        had_v_prefix = (t.front() == 'V');
        t.remove_prefix(1);
    }
    if (t.empty() || !std::isdigit(static_cast<unsigned char>(t.front()))) return false;

    std::size_t i = 0;
    std::string int_part;
    while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
        int_part.push_back(t[i++]);
    }
    if (int_part.empty() || i >= t.size()) return false;

    std::string frac_part;
    if (t[i] == 'V') {
        ++i;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
            frac_part.push_back(t[i++]);
        }
        if (i != t.size()) return false;
    } else if (t[i] == '.') {
        ++i;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
            frac_part.push_back(t[i++]);
        }
        if (frac_part.empty() || i + 1 != t.size() || t[i] != 'V') return false;
    } else if (t[i] == 'P') {
        ++i;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
            frac_part.push_back(t[i++]);
        }
        if (frac_part.empty()) return false;
        if (i == t.size()) {
            if (!had_v_prefix) return false;
        } else if (i + 1 == t.size() && t[i] == 'V') {
            // e.g. 3P3V
        } else {
            return false;
        }
    } else {
        return false;
    }

    double val = 0.0;
    for (char ch : int_part) {
        val = val * 10.0 + static_cast<double>(ch - '0');
        if (val > 1000.0) return false;
    }
    double place = 0.1;
    for (char ch : frac_part) {
        val += static_cast<double>(ch - '0') * place;
        place *= 0.1;
    }
    if (!std::isfinite(val) || val < 0.05 || val > 1000.0) return false;
    out_volts = neg ? -val : val;
    return true;
}

std::string format_voltage_label(double volts) {
    const long long cents = std::llround(std::fabs(volts) * 100.0);
    const bool is_neg = (volts < 0.0) && (cents > 0);
    const long long whole = cents / 100;
    const long long frac = cents % 100;
    std::string out;
    if (is_neg) out.push_back('-');
    out += std::to_string(whole);
    if (frac != 0) {
        out.push_back('.');
        out.push_back(static_cast<char>('0' + (frac / 10)));
        if (frac % 10 != 0) {
            out.push_back(static_cast<char>('0' + (frac % 10)));
        }
    }
    out += " V";
    return out;
}

std::string join_voltage_labels(const std::vector<std::string>& labels) {
    if (labels.empty()) return {};
    if (labels.size() == 1) return labels[0];
    if (labels.size() == 2) return labels[0] + " and " + labels[1];
    std::string out;
    const std::size_t shown = std::min<std::size_t>(labels.size(), 3);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i > 0) {
            if (i + 1 == shown && labels.size() <= 3) out += ", and ";
            else out += ", ";
        }
        out += labels[i];
    }
    if (labels.size() > 3) out += ", ...";
    return out;
}

GuiPadShape parse_layer_pad_shape(std::string_view shape) {
    if (shape == "circle") return GuiPadShape::Circle;
    if (shape == "oval") return GuiPadShape::Oval;
    if (shape == "roundrect") return GuiPadShape::RoundRect;
    if (shape == "trapezoid" || shape == "custom") return GuiPadShape::Trapezoid;
    return GuiPadShape::Rect;
}

// ---------------------------------------------------------------------------
// Deterministic Z-order indexed Ear-Clipping triangulator (Mapbox Earcut style)
// ---------------------------------------------------------------------------

struct EarNode {
    std::uint32_t vidx = 0;
    double x = 0.0;
    double y = 0.0;
    int prev = -1;
    int next = -1;
    std::uint32_t z = 0;
    int prev_z = -1;
    int next_z = -1;
    bool steiner = false;
};

double tri_cross(const EarNode& a, const EarNode& b, const EarNode& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool pts_eq(const EarNode& a, const EarNode& b) {
    return std::fabs(a.x - b.x) <= kEpsCoord && std::fabs(a.y - b.y) <= kEpsCoord;
}

bool point_in_tri_closed(const EarNode& a, const EarNode& b, const EarNode& c, const EarNode& p) {
    // Assumes positive orientation: tri_cross(a, b, c) > 0.
    return tri_cross(a, b, p) >= -kEpsArea &&
           tri_cross(b, c, p) >= -kEpsArea &&
           tri_cross(c, a, p) >= -kEpsArea;
}

bool point_in_open_wedge(const EarNode& apex, const EarNode& ray_right, const EarNode& ray_left,
                         const EarNode& q) {
    // Assumes tri_cross(apex, ray_right, ray_left) > 0.
    return tri_cross(apex, ray_right, q) > kEpsArea &&
           tri_cross(apex, q, ray_left) > kEpsArea;
}

bool on_segment(const EarNode& p, const EarNode& q, const EarNode& r) {
    return q.x <= std::max(p.x, r.x) + kEpsCoord && q.x >= std::min(p.x, r.x) - kEpsCoord &&
           q.y <= std::max(p.y, r.y) + kEpsCoord && q.y >= std::min(p.y, r.y) - kEpsCoord;
}

int sign_val(double v) {
    if (v > kEpsArea) return 1;
    if (v < -kEpsArea) return -1;
    return 0;
}

bool segments_intersect(const EarNode& p1, const EarNode& q1, const EarNode& p2, const EarNode& q2) {
    const int o1 = sign_val(tri_cross(p1, q1, p2));
    const int o2 = sign_val(tri_cross(p1, q1, q2));
    const int o3 = sign_val(tri_cross(p2, q2, p1));
    const int o4 = sign_val(tri_cross(p2, q2, q1));
    if (o1 != o2 && o3 != o4) return true;
    if (o1 == 0 && on_segment(p1, p2, q1)) return true;
    if (o2 == 0 && on_segment(p1, q2, q1)) return true;
    if (o3 == 0 && on_segment(p2, p1, q2)) return true;
    if (o4 == 0 && on_segment(p2, q1, q2)) return true;
    return false;
}

// Check if diagonal (a -> b) goes locally into the polygon interior at vertex a.
// Assumes positive-area (CCW) ring orientation where tri_cross(ap, a, an) > 0 is convex.
bool locally_inside(const std::vector<EarNode>& nodes, int a_idx, int b_idx) {
    const EarNode& a = nodes[static_cast<std::size_t>(a_idx)];
    const EarNode& ap = nodes[static_cast<std::size_t>(a.prev)];
    const EarNode& an = nodes[static_cast<std::size_t>(a.next)];
    const EarNode& b = nodes[static_cast<std::size_t>(b_idx)];
    if (tri_cross(ap, a, an) > 0.0) {
        // Convex corner at a: b must lie in the interior sector from (a -> an) to (a -> ap).
        return tri_cross(a, an, b) >= 0.0 && tri_cross(a, b, ap) >= 0.0;
    }
    // Reflex corner at a: b must lie outside the exterior sector from (a -> ap) to (a -> an).
    return tri_cross(a, b, an) < 0.0 || tri_cross(a, ap, b) < 0.0;
}

bool middle_inside(const std::vector<EarNode>& nodes, int start_idx, const EarNode& a, const EarNode& b) {
    const double mx = 0.5 * (a.x + b.x);
    const double my = 0.5 * (a.y + b.y);
    bool inside = false;
    int p = start_idx;
    int guard = 0;
    const int limit = static_cast<int>(nodes.size()) + 4;
    do {
        const EarNode& u = nodes[static_cast<std::size_t>(p)];
        const EarNode& v = nodes[static_cast<std::size_t>(u.next)];
        if (((u.y > my) != (v.y > my)) && (v.y != u.y) &&
            (mx < (v.x - u.x) * (my - u.y) / (v.y - u.y) + u.x)) {
            inside = !inside;
        }
        p = u.next;
        if (++guard > limit) break;
    } while (p != start_idx);
    return inside;
}

bool intersects_polygon(const std::vector<EarNode>& nodes, int start_idx, int a_idx, int b_idx) {
    const EarNode& a = nodes[static_cast<std::size_t>(a_idx)];
    const EarNode& b = nodes[static_cast<std::size_t>(b_idx)];
    int p = start_idx;
    int guard = 0;
    const int limit = static_cast<int>(nodes.size()) + 4;
    do {
        const int pn = nodes[static_cast<std::size_t>(p)].next;
        if (p != a_idx && pn != a_idx && p != b_idx && pn != b_idx) {
            const EarNode& u = nodes[static_cast<std::size_t>(p)];
            const EarNode& v = nodes[static_cast<std::size_t>(pn)];
            if (!pts_eq(u, a) && !pts_eq(v, a) && !pts_eq(u, b) && !pts_eq(v, b) &&
                segments_intersect(u, v, a, b)) {
                return true;
            }
        }
        p = pn;
        if (++guard > limit) break;
    } while (p != start_idx);
    return false;
}

bool is_valid_diagonal(const std::vector<EarNode>& nodes, int start_idx, int a_idx, int b_idx) {
    const EarNode& a = nodes[static_cast<std::size_t>(a_idx)];
    const EarNode& b = nodes[static_cast<std::size_t>(b_idx)];
    if (a.next == b_idx || a.prev == b_idx) return false;
    if (pts_eq(a, b)) return false;
    if (!locally_inside(nodes, a_idx, b_idx) || !locally_inside(nodes, b_idx, a_idx)) return false;
    if (!middle_inside(nodes, start_idx, a, b)) return false;
    if (intersects_polygon(nodes, start_idx, a_idx, b_idx)) return false;
    return true;
}

std::uint32_t morton_z_order(double x, double y, double min_x, double min_y, double inv_size) {
    const std::uint32_t xi = static_cast<std::uint32_t>(
        std::clamp(static_cast<int>((x - min_x) * inv_size), 0, 32767));
    const std::uint32_t yi = static_cast<std::uint32_t>(
        std::clamp(static_cast<int>((y - min_y) * inv_size), 0, 32767));
    std::uint32_t ix = xi;
    std::uint32_t iy = yi;
    ix = (ix | (ix << 8u)) & 0x00FF00FFu;
    ix = (ix | (ix << 4u)) & 0x0F0F0F0Fu;
    ix = (ix | (ix << 2u)) & 0x33333333u;
    ix = (ix | (ix << 1u)) & 0x55555555u;

    iy = (iy | (iy << 8u)) & 0x00FF00FFu;
    iy = (iy | (iy << 4u)) & 0x0F0F0F0Fu;
    iy = (iy | (iy << 2u)) & 0x33333333u;
    iy = (iy | (iy << 1u)) & 0x55555555u;

    return ix | (iy << 1u);
}

void remove_node(std::vector<EarNode>& nodes, int idx) {
    EarNode& n = nodes[static_cast<std::size_t>(idx)];
    nodes[static_cast<std::size_t>(n.prev)].next = n.next;
    nodes[static_cast<std::size_t>(n.next)].prev = n.prev;
    if (n.prev_z >= 0) nodes[static_cast<std::size_t>(n.prev_z)].next_z = n.next_z;
    if (n.next_z >= 0) nodes[static_cast<std::size_t>(n.next_z)].prev_z = n.prev_z;
    n.prev_z = -1;
    n.next_z = -1;
}

int filter_ring_points(std::vector<EarNode>& nodes, int start_idx) {
    if (start_idx < 0) return -1;
    int end_idx = start_idx;
    int p = start_idx;
    bool again = false;
    int guard = 0;
    const int limit = static_cast<int>(nodes.size()) * 4 + 16;

    do {
        again = false;
        const EarNode& np = nodes[static_cast<std::size_t>(p)];
        if (np.prev == p || np.next == p) return -1;
        const EarNode& nprev = nodes[static_cast<std::size_t>(np.prev)];
        const EarNode& nnext = nodes[static_cast<std::size_t>(np.next)];

        const bool dup = pts_eq(np, nnext);
        const bool spike = pts_eq(nprev, nnext);
        const double cr = tri_cross(nprev, np, nnext);
        const double dx1 = np.x - nprev.x;
        const double dy1 = np.y - nprev.y;
        const double dx2 = nnext.x - np.x;
        const double dy2 = nnext.y - np.y;
        const double scale = std::max(1.0, dx1 * dx1 + dy1 * dy1 + dx2 * dx2 + dy2 * dy2);
        const bool collinear_fwd = (!np.steiner) && (std::fabs(cr) <= 1e-12 * scale) &&
                                   ((dx1 * dx2 + dy1 * dy2) >= 0.0);

        if ((!np.steiner && (dup || spike || collinear_fwd)) || (dup && np.next != p)) {
            const int prev_i = np.prev;
            remove_node(nodes, p);
            p = prev_i;
            end_idx = prev_i;
            if (p == nodes[static_cast<std::size_t>(p)].next) return -1;
            again = true;
        } else {
            p = np.next;
        }
        if (++guard > limit) break;
    } while (again || p != end_idx);

    return end_idx;
}

int count_ring_nodes(const std::vector<EarNode>& nodes, int start_idx) {
    if (start_idx < 0) return 0;
    int count = 0;
    int p = start_idx;
    const int limit = static_cast<int>(nodes.size()) + 4;
    do {
        ++count;
        p = nodes[static_cast<std::size_t>(p)].next;
        if (count > limit) break;
    } while (p != start_idx);
    return count;
}

void index_ring_z_order(std::vector<EarNode>& nodes, int start_idx,
                        double min_x, double min_y, double inv_size) {
    std::vector<int> order;
    int p = start_idx;
    int guard = 0;
    const int limit = static_cast<int>(nodes.size()) + 4;
    do {
        EarNode& n = nodes[static_cast<std::size_t>(p)];
        n.z = morton_z_order(n.x, n.y, min_x, min_y, inv_size);
        n.prev_z = -1;
        n.next_z = -1;
        order.push_back(p);
        p = n.next;
        if (++guard > limit) break;
    } while (p != start_idx);

    std::sort(order.begin(), order.end(), [&](int lhs, int rhs) {
        const auto& a = nodes[static_cast<std::size_t>(lhs)];
        const auto& b = nodes[static_cast<std::size_t>(rhs)];
        if (a.z != b.z) return a.z < b.z;
        return lhs < rhs;
    });

    for (std::size_t i = 0; i < order.size(); ++i) {
        EarNode& n = nodes[static_cast<std::size_t>(order[i])];
        n.prev_z = (i > 0) ? order[i - 1] : -1;
        n.next_z = (i + 1 < order.size()) ? order[i + 1] : -1;
    }
}

bool vertex_blocks_ear(const std::vector<EarNode>& nodes,
                       int a_idx, int b_idx, int c_idx, int p_idx,
                       double tx0, double ty0, double tx1, double ty1) {
    if (p_idx == a_idx || p_idx == b_idx || p_idx == c_idx) return false;
    const EarNode& p = nodes[static_cast<std::size_t>(p_idx)];
    if (p.x < tx0 - kEpsCoord || p.x > tx1 + kEpsCoord ||
        p.y < ty0 - kEpsCoord || p.y > ty1 + kEpsCoord) {
        return false;
    }
    const EarNode& a = nodes[static_cast<std::size_t>(a_idx)];
    const EarNode& b = nodes[static_cast<std::size_t>(b_idx)];
    const EarNode& c = nodes[static_cast<std::size_t>(c_idx)];
    const EarNode& pp = nodes[static_cast<std::size_t>(p.prev)];
    const EarNode& pn = nodes[static_cast<std::size_t>(p.next)];

    // Handle keyhole bridge duplicate vertices sharing coordinates with a, b, or c:
    // they block the ear only if one of their incident edges enters the open triangle wedge.
    if (pts_eq(p, a)) {
        return point_in_open_wedge(a, b, c, pp) || point_in_open_wedge(a, b, c, pn);
    }
    if (pts_eq(p, b)) {
        return point_in_open_wedge(b, c, a, pp) || point_in_open_wedge(b, c, a, pn);
    }
    if (pts_eq(p, c)) {
        return point_in_open_wedge(c, a, b, pp) || point_in_open_wedge(c, a, b, pn);
    }

    if (!point_in_tri_closed(a, b, c, p)) return false;
    return tri_cross(pp, p, pn) <= kEpsArea;
}

bool is_ear(const std::vector<EarNode>& nodes, int ear_idx, bool hashed,
            double min_x, double min_y, double inv_size) {
    const EarNode& b = nodes[static_cast<std::size_t>(ear_idx)];
    const int a_idx = b.prev;
    const int c_idx = b.next;
    if (a_idx == c_idx) return false;
    const EarNode& a = nodes[static_cast<std::size_t>(a_idx)];
    const EarNode& c = nodes[static_cast<std::size_t>(c_idx)];

    if (tri_cross(a, b, c) <= kEpsArea) return false;

    const double tx0 = std::min({a.x, b.x, c.x});
    const double ty0 = std::min({a.y, b.y, c.y});
    const double tx1 = std::max({a.x, b.x, c.x});
    const double ty1 = std::max({a.y, b.y, c.y});

    if (!hashed) {
        int p = c.next;
        int guard = 0;
        const int limit = static_cast<int>(nodes.size()) + 4;
        while (p != a_idx) {
            if (vertex_blocks_ear(nodes, a_idx, ear_idx, c_idx, p, tx0, ty0, tx1, ty1)) {
                return false;
            }
            p = nodes[static_cast<std::size_t>(p)].next;
            if (++guard > limit) break;
        }
        return true;
    }

    const std::uint32_t min_z = morton_z_order(tx0 - 1e-4, ty0 - 1e-4, min_x, min_y, inv_size);
    const std::uint32_t max_z = morton_z_order(tx1 + 1e-4, ty1 + 1e-4, min_x, min_y, inv_size);
    int pz = b.prev_z;
    int nz = b.next_z;
    while (pz >= 0 && nodes[static_cast<std::size_t>(pz)].z >= min_z &&
           nz >= 0 && nodes[static_cast<std::size_t>(nz)].z <= max_z) {
        if (vertex_blocks_ear(nodes, a_idx, ear_idx, c_idx, pz, tx0, ty0, tx1, ty1)) return false;
        pz = nodes[static_cast<std::size_t>(pz)].prev_z;
        if (vertex_blocks_ear(nodes, a_idx, ear_idx, c_idx, nz, tx0, ty0, tx1, ty1)) return false;
        nz = nodes[static_cast<std::size_t>(nz)].next_z;
    }
    while (pz >= 0 && nodes[static_cast<std::size_t>(pz)].z >= min_z) {
        if (vertex_blocks_ear(nodes, a_idx, ear_idx, c_idx, pz, tx0, ty0, tx1, ty1)) return false;
        pz = nodes[static_cast<std::size_t>(pz)].prev_z;
    }
    while (nz >= 0 && nodes[static_cast<std::size_t>(nz)].z <= max_z) {
        if (vertex_blocks_ear(nodes, a_idx, ear_idx, c_idx, nz, tx0, ty0, tx1, ty1)) return false;
        nz = nodes[static_cast<std::size_t>(nz)].next_z;
    }
    return true;
}

int cure_local_intersections(std::vector<EarNode>& nodes, int start_idx, std::vector<GuiTriIndex>& out_tris) {
    int p = start_idx;
    int guard = 0;
    const int limit = static_cast<int>(nodes.size()) + 4;
    do {
        const int a_idx = nodes[static_cast<std::size_t>(p)].prev;
        const int next_p = nodes[static_cast<std::size_t>(p)].next;
        const int b_idx = nodes[static_cast<std::size_t>(next_p)].next;
        if (a_idx != b_idx &&
            !pts_eq(nodes[static_cast<std::size_t>(a_idx)], nodes[static_cast<std::size_t>(b_idx)]) &&
            segments_intersect(nodes[static_cast<std::size_t>(a_idx)], nodes[static_cast<std::size_t>(p)],
                               nodes[static_cast<std::size_t>(next_p)], nodes[static_cast<std::size_t>(b_idx)]) &&
            locally_inside(nodes, a_idx, b_idx) && locally_inside(nodes, b_idx, a_idx)) {
            out_tris.push_back({
                nodes[static_cast<std::size_t>(a_idx)].vidx,
                nodes[static_cast<std::size_t>(p)].vidx,
                nodes[static_cast<std::size_t>(b_idx)].vidx,
            });
            remove_node(nodes, p);
            remove_node(nodes, next_p);
            p = b_idx;
            start_idx = b_idx;
        }
        p = nodes[static_cast<std::size_t>(p)].next;
        if (++guard > limit) break;
    } while (p != start_idx);
    return filter_ring_points(nodes, start_idx);
}

int split_ring_diagonal(std::vector<EarNode>& nodes, int a_idx, int b_idx) {
    const int a2_idx = static_cast<int>(nodes.size());
    nodes.push_back(nodes[static_cast<std::size_t>(a_idx)]);
    const int b2_idx = static_cast<int>(nodes.size());
    nodes.push_back(nodes[static_cast<std::size_t>(b_idx)]);
    nodes[static_cast<std::size_t>(a2_idx)].prev_z = -1;
    nodes[static_cast<std::size_t>(a2_idx)].next_z = -1;
    nodes[static_cast<std::size_t>(b2_idx)].prev_z = -1;
    nodes[static_cast<std::size_t>(b2_idx)].next_z = -1;

    const int an = nodes[static_cast<std::size_t>(a_idx)].next;
    const int bp = nodes[static_cast<std::size_t>(b_idx)].prev;

    nodes[static_cast<std::size_t>(a_idx)].next = b_idx;
    nodes[static_cast<std::size_t>(b_idx)].prev = a_idx;

    nodes[static_cast<std::size_t>(a2_idx)].next = an;
    nodes[static_cast<std::size_t>(an)].prev = a2_idx;

    nodes[static_cast<std::size_t>(b2_idx)].next = a2_idx;
    nodes[static_cast<std::size_t>(a2_idx)].prev = b2_idx;

    nodes[static_cast<std::size_t>(bp)].next = b2_idx;
    nodes[static_cast<std::size_t>(b2_idx)].prev = bp;

    return b2_idx;
}

void triangulate_ring_iterative(std::vector<EarNode>& nodes, int root_start,
                                double min_x, double min_y, double inv_size,
                                std::vector<GuiTriIndex>& out_tris) {
    struct WorkRing {
        int start = -1;
        int pass = 0;
    };
    std::vector<WorkRing> stack;
    stack.push_back({root_start, 0});
    int split_budget = std::max(256, static_cast<int>(nodes.size()) / 2);

    while (!stack.empty()) {
        WorkRing wr = stack.back();
        stack.pop_back();
        int ear = wr.start;
        if (ear < 0) continue;

        int remaining = count_ring_nodes(nodes, ear);
        if (remaining < 3) continue;
        if (remaining == 3) {
            const int a = nodes[static_cast<std::size_t>(ear)].prev;
            const int c = nodes[static_cast<std::size_t>(ear)].next;
            if (tri_cross(nodes[static_cast<std::size_t>(a)],
                          nodes[static_cast<std::size_t>(ear)],
                          nodes[static_cast<std::size_t>(c)]) > kEpsArea) {
                out_tris.push_back({
                    nodes[static_cast<std::size_t>(a)].vidx,
                    nodes[static_cast<std::size_t>(ear)].vidx,
                    nodes[static_cast<std::size_t>(c)].vidx,
                });
            }
            continue;
        }

        const bool hashed = (remaining > 80 && inv_size > 0.0);
        if (hashed) {
            index_ring_z_order(nodes, ear, min_x, min_y, inv_size);
        }

        int stop = ear;
        int steps_since_clip = 0;

        while (nodes[static_cast<std::size_t>(ear)].prev != nodes[static_cast<std::size_t>(ear)].next) {
            if (++steps_since_clip > remaining + 4) {
                ear = stop;
            }
            const int prev_i = nodes[static_cast<std::size_t>(ear)].prev;
            const int next_i = nodes[static_cast<std::size_t>(ear)].next;

            if (is_ear(nodes, ear, hashed, min_x, min_y, inv_size)) {
                out_tris.push_back({
                    nodes[static_cast<std::size_t>(prev_i)].vidx,
                    nodes[static_cast<std::size_t>(ear)].vidx,
                    nodes[static_cast<std::size_t>(next_i)].vidx,
                });
                remove_node(nodes, ear);
                --remaining;
                steps_since_clip = 0;
                ear = nodes[static_cast<std::size_t>(next_i)].next;
                stop = nodes[static_cast<std::size_t>(next_i)].next;
                continue;
            }

            ear = next_i;
            if (ear == stop) {
                if (wr.pass == 0) {
                    const int filtered = filter_ring_points(nodes, ear);
                    if (filtered >= 0) stack.push_back({filtered, 1});
                } else if (wr.pass == 1) {
                    const int cured = cure_local_intersections(nodes, ear, out_tris);
                    if (cured >= 0) stack.push_back({cured, 2});
                } else if (wr.pass == 2 && split_budget > 0) {
                    --split_budget;
                    // Search for a valid interior diagonal to split the stuck ring into two halves.
                    bool did_split = false;
                    int a = ear;
                    int outer_guard = 0;
                    const int cur_len = count_ring_nodes(nodes, ear);
                    do {
                        int b = nodes[static_cast<std::size_t>(nodes[static_cast<std::size_t>(a)].next)].next;
                        int inner_guard = 0;
                        while (b != nodes[static_cast<std::size_t>(a)].prev && inner_guard < cur_len) {
                            if (nodes[static_cast<std::size_t>(a)].vidx != nodes[static_cast<std::size_t>(b)].vidx &&
                                is_valid_diagonal(nodes, ear, a, b)) {
                                int c = split_ring_diagonal(nodes, a, b);
                                const int r1 = filter_ring_points(nodes, a);
                                const int r2 = filter_ring_points(nodes, c);
                                if (r1 >= 0) stack.push_back({r1, 0});
                                if (r2 >= 0) stack.push_back({r2, 0});
                                did_split = true;
                                break;
                            }
                            b = nodes[static_cast<std::size_t>(b)].next;
                            ++inner_guard;
                        }
                        if (did_split) break;
                        a = nodes[static_cast<std::size_t>(a)].next;
                    } while (a != ear && ++outer_guard < cur_len);
                }
                break;
            }
        }
    }
}

struct LayerRoleStats {
    KiCadLayerKind kind = KiCadLayerKind::Signal;
    bool is_front = false;
    bool is_back = false;
    double board_area_mm2 = 1.0;

    double gnd_zone_area_mm2 = 0.0;
    double power_zone_area_mm2 = 0.0;
    double signal_zone_area_mm2 = 0.0;
    double total_zone_area_mm2 = 0.0;

    std::size_t gnd_track_count = 0;
    std::size_t power_track_count = 0;
    std::size_t signal_track_count = 0;
    double signal_track_len_mm = 0.0;

    std::size_t smd_pad_count = 0;
    std::size_t signal_smd_pad_count = 0;
    std::size_t power_smd_pad_count = 0;
    std::size_t gnd_smd_pad_count = 0;

    // Map quantized centivolts -> {formatted label, total filled area mm^2}
    std::map<int, std::pair<std::string, double>> power_zone_voltages;
    std::map<int, std::string> power_track_voltages;
};

std::vector<std::string> collect_sorted_voltages(const std::map<int, std::pair<std::string, double>>& vmap,
                                                 double total_power_area) {
    std::vector<std::string> out;
    const double min_area = total_power_area * 0.005;
    for (const auto& [cv, entry] : vmap) {
        (void)cv;
        if (entry.second >= min_area || vmap.size() <= 2) {
            out.push_back(entry.first);
        }
    }
    return out;
}

std::string infer_role_subtitle(const LayerRoleStats& st, bool& out_is_plane_layer) {
    out_is_plane_layer = false;
    const std::string prefix = st.is_front ? "Front \xC2\xB7 " : (st.is_back ? "Back \xC2\xB7 " : "");
    const bool outer = st.is_front || st.is_back;
    const std::size_t total_tracks = st.gnd_track_count + st.power_track_count + st.signal_track_count;
    const bool has_any_copper = (st.total_zone_area_mm2 > 1e-4) || (total_tracks > 0) || (st.smd_pad_count > 0);
    if (!has_any_copper) {
        return prefix + "Empty copper layer";
    }

    const double plane_coverage = (st.board_area_mm2 > 1e-3) ? (st.total_zone_area_mm2 / st.board_area_mm2) : 0.0;
    const bool has_gnd = (st.gnd_zone_area_mm2 > 1e-4) || (st.gnd_track_count > 0) || (st.gnd_smd_pad_count > 0);
    const bool has_pwr = (st.power_zone_area_mm2 > 1e-4) || (st.power_track_count > 0) || (st.power_smd_pad_count > 0);
    const bool has_sig = (st.signal_track_count > 0) || (st.signal_smd_pad_count > 0) ||
                         (st.signal_zone_area_mm2 > 1e-4);

    const std::vector<std::string> zone_volts = collect_sorted_voltages(st.power_zone_voltages, st.power_zone_area_mm2);

    // Inner layers with substantial filled plane coverage and minimal/no signal routing read as planes.
    const bool minimal_inner_signals =
        !outer && (st.smd_pad_count == 0) &&
        (st.signal_track_count <= 4 && st.signal_track_len_mm < 15.0);
    const bool pure_outer_plane =
        outer && (st.smd_pad_count == 0) && (st.signal_track_count == 0);
    const bool qualifies_plane =
        (st.total_zone_area_mm2 > 1e-4) &&
        ((plane_coverage >= 0.22) || (st.kind == KiCadLayerKind::Power)) &&
        (minimal_inner_signals || pure_outer_plane);

    if (qualifies_plane) {
        out_is_plane_layer = true;
        if (st.gnd_zone_area_mm2 > 0.0 && st.power_zone_area_mm2 <= 0.10 * st.gnd_zone_area_mm2) {
            return prefix + "Ground plane";
        }
        if (st.power_zone_area_mm2 > 0.0) {
            if (!zone_volts.empty()) {
                return prefix + "Power plane \xC2\xB7 " + join_voltage_labels(zone_volts);
            }
            return prefix + "Power plane";
        }
        return prefix + "Copper plane";
    }

    // Track whether substantial filled plane exists even on a mixed layer (used for visual drill styling).
    if (plane_coverage >= 0.30) {
        out_is_plane_layer = true;
    }

    if (has_sig) {
        if (has_pwr || has_gnd) {
            return prefix + "Signals and power";
        }
        return prefix + "Signals";
    }
    if (has_pwr) {
        if (!zone_volts.empty()) {
            return prefix + "Power \xC2\xB7 " + join_voltage_labels(zone_volts);
        }
        if (!st.power_track_voltages.empty()) {
            std::vector<std::string> tv;
            for (const auto& [cv, lbl] : st.power_track_voltages) {
                (void)cv;
                tv.push_back(lbl);
            }
            return prefix + "Power \xC2\xB7 " + join_voltage_labels(tv);
        }
        return prefix + "Power";
    }
    if (has_gnd) {
        return prefix + (plane_coverage >= 0.15 ? "Ground plane" : "Ground");
    }
    return prefix + "Signals";
}

}  // namespace

double gui_polygon_signed_area_mm2(const std::vector<GuiVec2>& ring) {
    if (ring.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const GuiVec2& a = ring[i];
        const GuiVec2& b = ring[(i + 1) % ring.size()];
        area2 += static_cast<double>(a.x) * static_cast<double>(b.y) -
                 static_cast<double>(b.x) * static_cast<double>(a.y);
    }
    return 0.5 * area2;
}

double gui_triangulated_area_mm2(const GuiTriangulatedPoly& mesh) {
    double total = 0.0;
    for (const auto& t : mesh.tris) {
        if (t.i0 >= mesh.vertices.size() || t.i1 >= mesh.vertices.size() || t.i2 >= mesh.vertices.size()) {
            continue;
        }
        const GuiVec2& a = mesh.vertices[t.i0];
        const GuiVec2& b = mesh.vertices[t.i1];
        const GuiVec2& c = mesh.vertices[t.i2];
        const double ax = static_cast<double>(b.x) - static_cast<double>(a.x);
        const double ay = static_cast<double>(b.y) - static_cast<double>(a.y);
        const double bx = static_cast<double>(c.x) - static_cast<double>(a.x);
        const double by = static_cast<double>(c.y) - static_cast<double>(a.y);
        total += 0.5 * std::fabs(ax * by - ay * bx);
    }
    return total;
}

GuiTriangulatedPoly gui_triangulate_polygon(const std::vector<GuiVec2>& ring) {
    GuiTriangulatedPoly out;
    if (ring.size() < 3) return out;

    // 1. Clean non-finite and consecutive duplicate points.
    std::vector<GuiVec2> cleaned;
    cleaned.reserve(ring.size());
    for (const auto& p : ring) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
        if (!cleaned.empty()) {
            const auto& prev = cleaned.back();
            if (std::fabs(static_cast<double>(p.x) - static_cast<double>(prev.x)) <= kEpsCoord &&
                std::fabs(static_cast<double>(p.y) - static_cast<double>(prev.y)) <= kEpsCoord) {
                continue;
            }
        }
        cleaned.push_back(p);
    }
    while (cleaned.size() >= 2 &&
           std::fabs(static_cast<double>(cleaned.front().x) - static_cast<double>(cleaned.back().x)) <= kEpsCoord &&
           std::fabs(static_cast<double>(cleaned.front().y) - static_cast<double>(cleaned.back().y)) <= kEpsCoord) {
        cleaned.pop_back();
    }
    if (cleaned.size() < 3) return out;

    // 2. Reject zero-area/degenerate polygons and normalize to positive signed area.
    const double signed_area = gui_polygon_signed_area_mm2(cleaned);
    if (!std::isfinite(signed_area) || std::fabs(signed_area) <= 1e-9) {
        return out;
    }
    if (signed_area < 0.0) {
        std::reverse(cleaned.begin(), cleaned.end());
    }

    out.area_mm2 = std::fabs(signed_area);
    out.min_x = out.max_x = cleaned[0].x;
    out.min_y = out.max_y = cleaned[0].y;
    for (const auto& p : cleaned) {
        out.min_x = std::min(out.min_x, p.x);
        out.max_x = std::max(out.max_x, p.x);
        out.min_y = std::min(out.min_y, p.y);
        out.max_y = std::max(out.max_y, p.y);
    }
    out.vertices = std::move(cleaned);

    const std::size_t n = out.vertices.size();
    if (n == 3) {
        out.tris.push_back({0u, 1u, 2u});
        return out;
    }

    // 3. Build contiguous circular doubly-linked vertex list.
    std::vector<EarNode> nodes;
    nodes.reserve(n + 64);
    for (std::size_t i = 0; i < n; ++i) {
        EarNode node;
        node.vidx = static_cast<std::uint32_t>(i);
        node.x = static_cast<double>(out.vertices[i].x);
        node.y = static_cast<double>(out.vertices[i].y);
        node.prev = static_cast<int>((i + n - 1) % n);
        node.next = static_cast<int>((i + 1) % n);
        nodes.push_back(node);
    }

    const int start = filter_ring_points(nodes, 0);
    if (start < 0) {
        out = GuiTriangulatedPoly{};
        return out;
    }

    const double span = std::max(static_cast<double>(out.max_x) - static_cast<double>(out.min_x),
                                 static_cast<double>(out.max_y) - static_cast<double>(out.min_y));
    const double inv_size = (span > 1e-9) ? (32767.0 / span) : 0.0;
    out.tris.reserve(n > 2 ? (n - 2) : 0);

    triangulate_ring_iterative(nodes, start,
                               static_cast<double>(out.min_x), static_cast<double>(out.min_y),
                               inv_size, out.tris);
    return out;
}

GuiLayerColor gui_layer_grid_color(std::string_view layer_name, int copper_order) {
    if (layer_name == "F.Cu") return {217, 59, 53, 255};    // #D93B35 coral red
    if (layer_name == "B.Cu") return {110, 133, 183, 255};  // #6E85B7 steel periwinkle blue

    static constexpr GuiLayerColor kInnerPalette[] = {
        {123, 216, 143, 255},  // In1.Cu: #7BD88F mint green
        {217, 148, 74, 255},   // In2.Cu: #D9944A warm amber/gold
        {90, 208, 216, 255},   // In3.Cu: #5AD0D8 turquoise/cyan
        {224, 108, 159, 255},  // In4.Cu: #E06C9F rose/magenta
        {184, 196, 220, 255},  // In5.Cu: #B8C4DC cool silver-lavender
        {63, 210, 232, 255},   // In6.Cu: #3FD2E8 sky cyan
        {163, 217, 91, 255},   // In7.Cu: #A3D95B bright lime
        {165, 138, 232, 255},  // In8.Cu: #A58AE8 soft violet
    };
    constexpr int kCount = static_cast<int>(sizeof(kInnerPalette) / sizeof(kInnerPalette[0]));

    int inner_idx = std::max(0, copper_order - 1);
    if (layer_name.size() > 5 && layer_name.substr(0, 2) == "In" &&
        layer_name.substr(layer_name.size() - 3) == ".Cu") {
        int parsed = 0;
        bool ok = true;
        for (std::size_t i = 2; i + 3 < layer_name.size(); ++i) {
            const char ch = layer_name[i];
            if (!std::isdigit(static_cast<unsigned char>(ch))) {
                ok = false;
                break;
            }
            parsed = parsed * 10 + (ch - '0');
        }
        if (ok && parsed >= 1) {
            inner_idx = parsed - 1;
        }
    }
    return kInnerPalette[inner_idx % kCount];
}

bool gui_is_ground_net_name(std::string_view net_name) {
    if (net_name.empty()) return false;
    const std::string leaf_u = to_upper_ascii(net_leaf_name(net_name));
    if (is_ground_token(leaf_u)) return true;
    const auto tokens = split_net_tokens(leaf_u);
    if (tokens.empty()) return false;
    if (is_ground_token(tokens.front()) || is_ground_token(tokens.back())) return true;
    return false;
}

std::string gui_extract_power_voltage_label(std::string_view net_name, double* out_volts) {
    if (net_name.empty()) return {};
    if (gui_is_ground_net_name(net_name)) return {};
    const std::string leaf_u = to_upper_ascii(net_leaf_name(net_name));
    // Skip KiCad auto-generated unnamed component nets like "Net-(U2-VSET2)".
    if (leaf_u.rfind("NET-(", 0) == 0) return {};

    const auto tokens = split_net_tokens(leaf_u);
    for (const auto& tok : tokens) {
        double volts = 0.0;
        if (parse_voltage_token(tok, volts)) {
            if (out_volts) *out_volts = volts;
            return format_voltage_label(volts);
        }
    }
    return {};
}

bool gui_is_power_net_name(std::string_view net_name) {
    if (net_name.empty() || gui_is_ground_net_name(net_name)) return false;
    if (!gui_extract_power_voltage_label(net_name).empty()) return true;
    const std::string leaf_u = to_upper_ascii(net_leaf_name(net_name));
    if (leaf_u.rfind("NET-(", 0) == 0) return false;
    const auto tokens = split_net_tokens(leaf_u);
    for (const auto& tok : tokens) {
        std::string_view tv(tok);
        if (!tv.empty() && (tv.front() == '+' || tv.front() == '-')) tv.remove_prefix(1);
        if (is_power_keyword_token(tv)) return true;
    }
    return false;
}

bool gui_load_layer_grid_text(std::string_view kicad_pcb_text,
                              const std::string& display_name,
                              GuiLayerGridScene& out,
                              std::string& error) {
    out = GuiLayerGridScene{};
    error.clear();

    try {
        const KiCadPcb pcb = read_kicad_pcb(kicad_pcb_text, UnknownBoardToken::Preserve);

        GuiLayerGridScene loaded;
        loaded.file_name = display_name;

        std::vector<std::string> copper_names = pcb.copper_layer_names();
        if (copper_names.empty()) {
            copper_names = {"F.Cu", "B.Cu"};
        }

        const std::size_t n_layers = copper_names.size();
        loaded.layers.resize(n_layers);
        std::vector<LayerRoleStats> stats(n_layers);
        std::map<std::string, std::size_t> layer_index;

        for (std::size_t i = 0; i < n_layers; ++i) {
            auto& ldata = loaded.layers[i];
            ldata.name = copper_names[i];
            ldata.copper_order = static_cast<int>(i);
            ldata.color = gui_layer_grid_color(ldata.name, ldata.copper_order);
            layer_index[ldata.name] = i;

            stats[i].is_front = (ldata.name == "F.Cu");
            stats[i].is_back = (ldata.name == "B.Cu");
            if (const KiCadLayer* kl = pcb.find_layer(ldata.name)) {
                stats[i].kind = kl->kind;
            }
        }

        bool has_bounds = false;
        auto grow_bounds = [&](double x_mm, double y_mm) {
            if (!std::isfinite(x_mm) || !std::isfinite(y_mm)) return;
            if (!has_bounds) {
                loaded.min_x_mm = loaded.max_x_mm = x_mm;
                loaded.min_y_mm = loaded.max_y_mm = y_mm;
                has_bounds = true;
            } else {
                loaded.min_x_mm = std::min(loaded.min_x_mm, x_mm);
                loaded.max_x_mm = std::max(loaded.max_x_mm, x_mm);
                loaded.min_y_mm = std::min(loaded.min_y_mm, y_mm);
                loaded.max_y_mm = std::max(loaded.max_y_mm, y_mm);
            }
        };

        // 1. Edge.Cuts outline
        const detail::EdgeCuts cuts = detail::read_edge_cuts(pcb);
        loaded.outline_edges_mm.reserve(cuts.segments.size());
        for (const auto& seg : cuts.segments) {
            const double x1 = seg.a.x * 0.001;
            const double y1 = seg.a.y * 0.001;
            const double x2 = seg.b.x * 0.001;
            const double y2 = seg.b.y * 0.001;
            loaded.outline_edges_mm.push_back({static_cast<float>(x1), static_cast<float>(y1),
                                               static_cast<float>(x2), static_cast<float>(y2)});
            grow_bounds(x1, y1);
            grow_bounds(x2, y2);
        }
        double outline_area_mm2 = 0.0;
        if (cuts.outline.size() >= 3) {
            std::vector<GuiVec2> poly;
            poly.reserve(cuts.outline.size());
            for (const auto& pt : cuts.outline) {
                const double x = pt.x * 0.001;
                const double y = pt.y * 0.001;
                poly.push_back({static_cast<float>(x), static_cast<float>(y)});
                grow_bounds(x, y);
            }
            outline_area_mm2 = std::fabs(gui_polygon_signed_area_mm2(poly));
            loaded.outline_polygons_mm.push_back(std::move(poly));
        }

        // 2. Filled copper zones (per layer, triangulated once on load)
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout) continue;
            for (const auto& fp : zone.filled_polygons) {
                if (fp.pts_um.size() < 3) continue;
                const auto it = layer_index.find(fp.layer);
                if (it == layer_index.end()) continue;
                const std::size_t lidx = it->second;

                std::vector<GuiVec2> ring;
                ring.reserve(fp.pts_um.size());
                for (const auto& pt : fp.pts_um) {
                    const double xm = pt.x * 0.001;
                    const double ym = pt.y * 0.001;
                    ring.push_back({static_cast<float>(xm), static_cast<float>(ym)});
                    grow_bounds(xm, ym);
                }

                GuiTriangulatedPoly mesh = gui_triangulate_polygon(ring);
                if (mesh.tris.empty()) continue;
                const std::string& net = fp.net_name.empty() ? zone.net_name : fp.net_name;
                mesh.net_name = net;

                auto& st = stats[lidx];
                st.total_zone_area_mm2 += mesh.area_mm2;
                if (gui_is_ground_net_name(net)) {
                    st.gnd_zone_area_mm2 += mesh.area_mm2;
                } else if (gui_is_power_net_name(net)) {
                    st.power_zone_area_mm2 += mesh.area_mm2;
                    double volts = 0.0;
                    const std::string vlbl = gui_extract_power_voltage_label(net, &volts);
                    if (!vlbl.empty()) {
                        const int cv = static_cast<int>(std::lround(volts * 100.0));
                        auto& entry = st.power_zone_voltages[cv];
                        if (entry.first.empty()) entry.first = vlbl;
                        entry.second += mesh.area_mm2;
                    }
                } else {
                    st.signal_zone_area_mm2 += mesh.area_mm2;
                }

                loaded.layers[lidx].filled_zones.push_back(std::move(mesh));
                ++loaded.layers[lidx].filled_zone_count;
            }
        }

        // 3. Tracks & arcs per layer
        auto classify_track_stats = [&](std::size_t lidx, std::string_view net_name, double len_mm) {
            auto& st = stats[lidx];
            if (gui_is_ground_net_name(net_name)) {
                ++st.gnd_track_count;
            } else if (gui_is_power_net_name(net_name)) {
                ++st.power_track_count;
                double volts = 0.0;
                const std::string vlbl = gui_extract_power_voltage_label(net_name, &volts);
                if (!vlbl.empty()) {
                    const int cv = static_cast<int>(std::lround(volts * 100.0));
                    st.power_track_voltages[cv] = vlbl;
                }
            } else {
                ++st.signal_track_count;
                st.signal_track_len_mm += len_mm;
            }
        };

        for (const auto& seg : pcb.segments) {
            const auto it = layer_index.find(seg.layer);
            if (it == layer_index.end()) continue;
            const std::size_t lidx = it->second;
            const double x1 = seg.start_um.x * 0.001;
            const double y1 = seg.start_um.y * 0.001;
            const double x2 = seg.end_um.x * 0.001;
            const double y2 = seg.end_um.y * 0.001;
            loaded.layers[lidx].tracks.push_back({
                static_cast<float>(x1), static_cast<float>(y1),
                static_cast<float>(x2), static_cast<float>(y2),
                static_cast<float>(std::max(0.05, seg.width_um * 0.001)),
                seg.net_name,
            });
            ++loaded.layers[lidx].track_count;
            classify_track_stats(lidx, seg.net_name, std::hypot(x2 - x1, y2 - y1));
            grow_bounds(x1, y1);
            grow_bounds(x2, y2);
        }
        for (const auto& arc : pcb.arcs) {
            const auto it = layer_index.find(arc.layer);
            if (it == layer_index.end()) continue;
            const std::size_t lidx = it->second;
            const auto chords = arc.chords(false);
            double arc_len_mm = 0.0;
            for (const auto& ch : chords) {
                const double x1 = ch.start_um.x * 0.001;
                const double y1 = ch.start_um.y * 0.001;
                const double x2 = ch.end_um.x * 0.001;
                const double y2 = ch.end_um.y * 0.001;
                loaded.layers[lidx].tracks.push_back({
                    static_cast<float>(x1), static_cast<float>(y1),
                    static_cast<float>(x2), static_cast<float>(y2),
                    static_cast<float>(std::max(0.05, ch.width_um * 0.001)),
                    arc.net_name,
                });
                arc_len_mm += std::hypot(x2 - x1, y2 - y1);
                grow_bounds(x1, y1);
                grow_bounds(x2, y2);
            }
            ++loaded.layers[lidx].track_count;
            classify_track_stats(lidx, arc.net_name, arc_len_mm);
        }

        // 4. Vias spanning each copper layer
        for (const auto& via : pcb.vias) {
            const double x = via.position_um.x * 0.001;
            const double y = via.position_um.y * 0.001;
            grow_bounds(x, y);

            GuiLayerVia lv;
            lv.x = static_cast<float>(x);
            lv.y = static_cast<float>(y);
            lv.size_mm = static_cast<float>(std::max(0.15, via.size_um * 0.001));
            lv.drill_mm = static_cast<float>(std::max(0.08, via.drill_um * 0.001));
            lv.net_name = via.net_name;

            std::size_t s_idx = 0;
            std::size_t e_idx = n_layers - 1;
            if (!via.start_layer.empty()) {
                if (const auto it = layer_index.find(via.start_layer); it != layer_index.end()) s_idx = it->second;
            }
            if (!via.end_layer.empty()) {
                if (const auto it = layer_index.find(via.end_layer); it != layer_index.end()) e_idx = it->second;
            }
            if (s_idx > e_idx) std::swap(s_idx, e_idx);

            for (std::size_t li = s_idx; li <= e_idx; ++li) {
                loaded.layers[li].vias.push_back(lv);
            }
        }

        // 5. Pads (SMD, connect, thru_hole, and NPTH drill holes)
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                const double px = pad.position_um.x * 0.001;
                const double py = pad.position_um.y * 0.001;
                grow_bounds(px, py);

                const bool is_npth = (pad.pad_type == "np_thru_hole");
                const bool is_th = (pad.pad_type == "thru_hole");

                GuiLayerPad lp;
                lp.pad.x = static_cast<float>(px);
                lp.pad.y = static_cast<float>(py);
                lp.pad.sx = static_cast<float>(std::max(0.10, pad.size_um.x * 0.001));
                lp.pad.sy = static_cast<float>(std::max(0.10, pad.size_um.y * 0.001));
                lp.pad.rot_deg = static_cast<float>(pad.rotation_deg);
                lp.pad.drill_mm = static_cast<float>(std::max(0.0, pad.drill_um * 0.001));
                lp.pad.roundrect_rratio = static_cast<float>(pad.roundrect_rratio.value_or(0.25));
                lp.pad.thru_hole = is_th || is_npth;
                lp.pad.shape = parse_layer_pad_shape(pad.pad_shape);
                lp.pad.ref = fp.reference;
                lp.npth = is_npth;
                lp.drill_is_oval = pad.drill_is_oval;
                lp.drill_sx_mm = static_cast<float>(std::max(0.0, (pad.drill_size_um.x > 0.0 ? pad.drill_size_um.x : pad.drill_um) * 0.001));
                lp.drill_sy_mm = static_cast<float>(std::max(0.0, (pad.drill_size_um.y > 0.0 ? pad.drill_size_um.y : pad.drill_um) * 0.001));
                lp.net_name = pad.net_name;

                if (is_npth || is_th) {
                    // Drill holes cut cleanly through every copper layer.
                    if (lp.pad.drill_mm > 0.05f || lp.drill_sx_mm > 0.05f) {
                        for (std::size_t li = 0; li < n_layers; ++li) {
                            loaded.layers[li].drill_holes.push_back(lp);
                        }
                    }
                    if (is_th) {
                        for (std::size_t li = 0; li < n_layers; ++li) {
                            const bool on_cu = !pad.has_layer_list || pad.on_layer(loaded.layers[li].name);
                            if (on_cu) {
                                GuiLayerPad copy = lp;
                                copy.pad.layer_idx = static_cast<int>(li);
                                loaded.layers[li].pads.push_back(std::move(copy));
                            }
                        }
                    }
                    continue;
                }

                // SMD or edge-connect pad: place on each matching copper layer.
                std::vector<std::size_t> target_layers;
                if (!pad.copper_layers.empty()) {
                    for (const auto& cl : pad.copper_layers) {
                        if (const auto it = layer_index.find(cl); it != layer_index.end()) {
                            target_layers.push_back(it->second);
                        }
                    }
                } else if (!pad.has_layer_list) {
                    const std::string fallback_layer = (fp.layer == "B.Cu") ? "B.Cu" : "F.Cu";
                    if (const auto it = layer_index.find(fallback_layer); it != layer_index.end()) {
                        target_layers.push_back(it->second);
                    }
                }

                for (std::size_t li : target_layers) {
                    GuiLayerPad copy = lp;
                    copy.pad.layer_idx = static_cast<int>(li);
                    loaded.layers[li].pads.push_back(std::move(copy));
                    ++loaded.layers[li].smd_pad_count;

                    auto& st = stats[li];
                    ++st.smd_pad_count;
                    if (gui_is_ground_net_name(pad.net_name)) {
                        ++st.gnd_smd_pad_count;
                    } else if (gui_is_power_net_name(pad.net_name)) {
                        ++st.power_smd_pad_count;
                    } else if (!pad.net_name.empty()) {
                        ++st.signal_smd_pad_count;
                    }
                }
            }
        }

        if (!has_bounds) {
            loaded.min_x_mm = 0.0;
            loaded.max_x_mm = 100.0;
            loaded.min_y_mm = 0.0;
            loaded.max_y_mm = 80.0;
        }
        if (loaded.outline_polygons_mm.empty()) {
            const float x0 = static_cast<float>(loaded.min_x_mm);
            const float y0 = static_cast<float>(loaded.min_y_mm);
            const float x1 = static_cast<float>(loaded.max_x_mm);
            const float y1 = static_cast<float>(loaded.max_y_mm);
            loaded.outline_polygons_mm.push_back({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
            if (loaded.outline_edges_mm.empty()) {
                loaded.outline_edges_mm = {{x0, y0, x1, y0}, {x1, y0, x1, y1}, {x1, y1, x0, y1}, {x0, y1, x0, y0}};
            }
        }

        const double bbox_area_mm2 = std::max(1.0, loaded.width_mm() * loaded.height_mm());
        const double board_area_mm2 = (outline_area_mm2 > 1.0) ? outline_area_mm2 : bbox_area_mm2;

        // 6. Infer accurate per-layer role subtitles from actual copper and net data.
        for (std::size_t li = 0; li < n_layers; ++li) {
            stats[li].board_area_mm2 = board_area_mm2;
            bool is_plane = false;
            loaded.layers[li].role_subtitle = infer_role_subtitle(stats[li], is_plane);
            loaded.layers[li].is_plane_layer = is_plane;
        }

        loaded.loaded = true;
        out = std::move(loaded);
        return true;
    } catch (const std::exception& ex) {
        out = GuiLayerGridScene{};
        error = std::string("Cannot load KiCad board layers: ") + ex.what();
        return false;
    }
}

bool gui_load_layer_grid_file(const std::string& path,
                              GuiLayerGridScene& out,
                              std::string& error) {
    out = GuiLayerGridScene{};
    error.clear();
    if (path.empty()) {
        error = "Board file path is empty.";
        return false;
    }
    try {
        const fs::path p(path);
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            error = "Cannot open board file '" + path + "'.";
            return false;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        if (!gui_load_layer_grid_text(ss.str(), p.filename().string(), out, error)) {
            return false;
        }
        out.file_path = path;
        return true;
    } catch (const std::exception& ex) {
        out = GuiLayerGridScene{};
        error = std::string("Cannot read board file: ") + ex.what();
        return false;
    }
}

bool gui_layer_grid_sync_from_quick_scene(const GuiQuickBoardScene& quick_scene,
                                          GuiLayerGridScene& grid_scene,
                                          std::string& error) {
    error.clear();
    if (!quick_scene.loaded || quick_scene.file_path.empty()) {
        grid_scene = GuiLayerGridScene{};
        return true;
    }
    if (grid_scene.loaded && grid_scene.file_path == quick_scene.file_path) {
        return true;
    }
    return gui_load_layer_grid_file(quick_scene.file_path, grid_scene, error);
}

void GuiLayerGridCamera::fit(const GuiLayerGridScene& scene, float tile_w, float tile_h, float margin_frac) {
    center_x_mm = static_cast<float>(scene.center_x_mm());
    center_y_mm = static_cast<float>(scene.center_y_mm());
    const float bw = std::max(1.0f, static_cast<float>(scene.width_mm()));
    const float bh = std::max(1.0f, static_cast<float>(scene.height_mm()));
    const float keep = std::clamp(1.0f - 2.0f * margin_frac, 0.2f, 0.98f);
    const float usable_w = std::max(24.0f, tile_w * keep);
    const float usable_h = std::max(24.0f, tile_h * keep);
    px_per_mm = std::clamp(std::min(usable_w / bw, usable_h / bh), 0.15f, 400.0f);
}

GuiVec2 GuiLayerGridCamera::world_to_screen(float wx_mm, float wy_mm,
                                            float origin_x, float origin_y,
                                            float view_w, float view_h) const {
    return {
        origin_x + view_w * 0.5f + (wx_mm - center_x_mm) * px_per_mm,
        origin_y + view_h * 0.5f + (wy_mm - center_y_mm) * px_per_mm,
    };
}

GuiVec2 GuiLayerGridCamera::screen_to_world(float sx, float sy,
                                            float origin_x, float origin_y,
                                            float view_w, float view_h) const {
    const float scale = std::max(0.01f, px_per_mm);
    return {
        center_x_mm + (sx - (origin_x + view_w * 0.5f)) / scale,
        center_y_mm + (sy - (origin_y + view_h * 0.5f)) / scale,
    };
}

void GuiLayerGridCamera::pan_pixels(float dx_px, float dy_px) {
    const float scale = std::max(0.01f, px_per_mm);
    center_x_mm -= dx_px / scale;
    center_y_mm -= dy_px / scale;
}

void GuiLayerGridCamera::zoom_at_screen(float factor, float sx, float sy,
                                        float origin_x, float origin_y,
                                        float view_w, float view_h) {
    if (!std::isfinite(factor) || factor <= 0.0f) return;
    const GuiVec2 before = screen_to_world(sx, sy, origin_x, origin_y, view_w, view_h);
    px_per_mm = std::clamp(px_per_mm * factor, 0.15f, 400.0f);
    const GuiVec2 after = screen_to_world(sx, sy, origin_x, origin_y, view_w, view_h);
    center_x_mm += (before.x - after.x);
    center_y_mm += (before.y - after.y);
}

int gui_effective_grid_columns(GuiLayerGridColumns requested,
                               std::size_t layer_count,
                               float avail_w,
                               float min_tile_w) {
    const int req = static_cast<int>(requested);
    const int max_by_layers = std::max(1, static_cast<int>(layer_count));
    const float safe_min = std::max(80.0f, min_tile_w);
    const int max_by_width = std::max(1, static_cast<int>(std::floor(avail_w / safe_min)));
    return std::clamp(req, 1, std::min(max_by_layers, max_by_width));
}

float gui_compute_tile_height(const GuiLayerGridScene& scene,
                              float tile_w,
                              float min_h,
                              float max_h) {
    const float safe_w = std::max(60.0f, tile_w);
    const float bw = std::max(1.0f, static_cast<float>(scene.width_mm()));
    const float bh = std::max(1.0f, static_cast<float>(scene.height_mm()));
    const float aspect = std::clamp(bh / bw, 0.35f, 1.45f);
    const float raw_h = std::round(safe_w * aspect);
    return std::clamp(raw_h, min_h, std::max(min_h, max_h));
}

}  // namespace kr
