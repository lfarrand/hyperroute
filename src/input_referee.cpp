// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/input_referee.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/dsn_reader.hpp"
#include "kr/geometry.hpp"
#include "kr/placement_io.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct Mat2 {
    double a00 = 1.0;
    double a01 = 0.0;
    double a10 = 0.0;
    double a11 = 1.0;

    Vec2 apply(Vec2 v) const {
        return {a00 * v.x + a01 * v.y, a10 * v.x + a11 * v.y};
    }
};

Mat2 mul_mat2(const Mat2& a, const Mat2& b) {
    return {
        a.a00 * b.a00 + a.a01 * b.a10,
        a.a00 * b.a01 + a.a01 * b.a11,
        a.a10 * b.a00 + a.a11 * b.a10,
        a.a10 * b.a01 + a.a11 * b.a11,
    };
}

Mat2 flip_y_mat2() {
    return {1.0, 0.0, 0.0, -1.0};
}

// Matches kicad_rotate_point in src/kicad_pcb.cpp (KiCad Y-down frame, +deg CCW on screen).
Mat2 kicad_rot_mat2(double deg) {
    double rem = std::fmod(deg, 360.0);
    if (rem < 0.0) rem += 360.0;
    auto near_deg = [&](double target) {
        return std::abs(rem - target) < 1e-9 || std::abs(rem - (target + 360.0)) < 1e-9;
    };
    if (near_deg(0.0)) return {1.0, 0.0, 0.0, 1.0};
    if (near_deg(90.0)) return {0.0, 1.0, -1.0, 0.0};
    if (near_deg(180.0)) return {-1.0, 0.0, 0.0, -1.0};
    if (near_deg(270.0)) return {0.0, -1.0, 1.0, 0.0};
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {c, s, -s, c};
}

Vec2 kicad_rot_vec(Vec2 v, double deg) {
    return kicad_rot_mat2(deg).apply(v);
}

struct Rigid2D {
    Mat2 q;
    Vec2 t;
    int det = 1;
    double max_residual_um = 0.0;
    std::size_t worst_index = 0;

    Vec2 apply(Vec2 p) const { return q.apply(p) + t; }
};

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool parse_double_strict(std::string_view sv, double& out) {
    if (sv.empty()) return false;
    std::string s(sv);
    std::size_t pos = 0;
    try {
        out = std::stod(s, &pos);
    } catch (...) {
        return false;
    }
    return pos == s.size() && std::isfinite(out);
}

double normalize_angle_deg(double deg) {
    double rem = std::fmod(deg, 360.0);
    if (rem < 0.0) rem += 360.0;
    if (std::abs(rem - 360.0) < 1e-9 || std::abs(rem) < 1e-9) rem = 0.0;
    return rem;
}

double angular_diff_deg(double a, double b) {
    double d = std::abs(normalize_angle_deg(a) - normalize_angle_deg(b));
    if (d > 180.0) d = 360.0 - d;
    return d;
}

std::string fmt_num(double v, int prec = 3) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    if (std::abs(v) < 1e-12) v = 0.0;
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

std::string escape_json(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0x0Fu]);
                    out.push_back(kHex[c & 0x0Fu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

bool is_truthy_property(std::string_view value) {
    const std::string low = to_lower_ascii(value);
    return low == "yes" || low == "true" || low == "1" || low == "on";
}

bool is_top_only_value(std::string_view value) {
    const std::string low = to_lower_ascii(value);
    return low == "top-only" || low == "top_only" || low == "top" ||
           low == "front-only" || low == "front_only" || low == "front" ||
           low == "f.cu";
}

// ---------------------------------------------------------------------------
// Extracted referee representation of pads and components
// ---------------------------------------------------------------------------

struct RefereePad {
    std::string pad_number;
    std::string pad_type;      // "smd", "thru_hole", "np_thru_hole", "connect"
    std::string pad_shape;     // "circle", "rect", "oval", "roundrect", "trapezoid", "custom"
    Vec2 local_pos_um;
    Vec2 world_pos_um;
    double world_rot_deg = 0.0;
    Vec2 size_um;
    double roundrect_rratio = 0.0;
    std::optional<double> chamfer_ratio;
    std::string drill_shape = "none";  // "none", "circle", "oval"
    Vec2 drill_size_um;
    Vec2 drill_offset_um;
    std::vector<std::string> copper_layers;  // sorted canonical copper layer names
    std::string net_name;
    std::size_t source_index = 0;

    bool has_copper() const { return !copper_layers.empty(); }
};

struct RefereeComponent {
    std::string reference;
    PlacementSide side = PlacementSide::Front;
    Vec2 position_um;
    double rotation_deg = 0.0;
    bool locked = false;
    bool top_only = false;
    std::vector<RefereePad> pads;  // copper and drilled pads (paste-only apertures excluded)
    PlacementCourtyard front_courtyard;
    PlacementCourtyard back_courtyard;
};

struct RefereeBoard {
    std::vector<std::string> copper_layers;
    bool board_top_only = false;
    std::vector<RefereeComponent> components;
    std::map<std::string, std::size_t> by_ref;
    std::vector<std::string> duplicate_refs;
    PlacementBoard placement;
};

void parse_pad_drill(const KiCadSExpr& pad_node, std::string& drill_shape,
                     Vec2& drill_size_um, Vec2& drill_offset_um) {
    drill_shape = "none";
    drill_size_um = {0.0, 0.0};
    drill_offset_um = {0.0, 0.0};

    const auto* dr = pad_node.find("drill");
    if (!dr || dr->size() < 2) return;

    bool oval = false;
    std::vector<double> dims;
    for (std::size_t i = 1; i < dr->size(); ++i) {
        const auto& tok = dr->items[i];
        if (tok.is_list) continue;
        if (tok.atom == "oval") {
            oval = true;
            continue;
        }
        double val = 0.0;
        if (parse_double_strict(tok.atom, val)) {
            dims.push_back(val * 1000.0);
        }
    }
    if (oval && !dims.empty()) {
        const double dx = dims[0];
        const double dy = dims.size() >= 2 ? dims[1] : dims[0];
        if (dx > 0.0 || dy > 0.0) {
            drill_shape = "oval";
            drill_size_um = {dx, dy};
        }
    } else if (!dims.empty() && dims[0] > 0.0) {
        drill_shape = "circle";
        drill_size_um = {dims[0], dims[0]};
    }

    if (const auto* off = dr->find("offset"); off && off->size() >= 3) {
        double ox = 0.0;
        double oy = 0.0;
        if (!off->items[1].is_list && !off->items[2].is_list &&
            parse_double_strict(off->items[1].atom, ox) &&
            parse_double_strict(off->items[2].atom, oy)) {
            drill_offset_um = {ox * 1000.0, oy * 1000.0};
        }
    }
}

RefereeBoard extract_referee_board(const KiCadPcb& pcb) {
    RefereeBoard rb;
    rb.copper_layers = pcb.copper_layer_names();
    rb.placement = extract_placement_board(pcb);

    // Check board-level top-only assembly declarations.
    for (const auto& prop : pcb.properties) {
        const std::string key = to_lower_ascii(prop.key);
        if ((key == "assembly_side" || key == "allowed_side" || key == "hyperroute_assembly_side") &&
            is_top_only_value(prop.value)) {
            rb.board_top_only = true;
        } else if ((key == "top_only" || key == "top-only" || key == "hyperroute_top_only") &&
                   is_truthy_property(prop.value)) {
            rb.board_top_only = true;
        }
    }

    // Build index from top_level_index to PlacementPart for courtyards.
    std::map<std::size_t, std::size_t> part_by_tli;
    for (std::size_t i = 0; i < rb.placement.parts.size(); ++i) {
        part_by_tli[rb.placement.parts[i].top_level_index] = i;
    }

    std::set<std::string> seen_refs;
    std::set<std::string> dup_set;

    for (const auto& fp : pcb.footprints) {
        if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
        const auto& fp_node = pcb.root.items[fp.top_level_index];

        RefereeComponent comp;
        comp.reference = fp.reference;
        comp.side = (fp.layer == "B.Cu") ? PlacementSide::Back : PlacementSide::Front;
        comp.position_um = fp.position_um;
        comp.rotation_deg = normalize_angle_deg(fp.rotation_deg);
        comp.locked = fp.locked;

        // Read footprint-level properties for top-only or fixed declarations.
        for (const auto* prop : fp_node.find_all("property")) {
            if (prop->size() < 3 || prop->items[1].is_list || prop->items[2].is_list) continue;
            const std::string key = to_lower_ascii(prop->items[1].atom);
            const std::string& val = prop->items[2].atom;
            if ((key == "assembly_side" || key == "allowed_side" || key == "hyperroute_assembly_side") &&
                is_top_only_value(val)) {
                comp.top_only = true;
            } else if ((key == "top_only" || key == "top-only" || key == "hyperroute_top_only") &&
                       is_truthy_property(val)) {
                comp.top_only = true;
            } else if (key == "hyperroute_locked" && is_truthy_property(val)) {
                comp.locked = true;
            }
        }

        if (auto it = part_by_tli.find(fp.top_level_index); it != part_by_tli.end()) {
            const auto& ppart = rb.placement.parts[it->second];
            comp.front_courtyard = ppart.front_courtyard;
            comp.back_courtyard = ppart.back_courtyard;
        }

        // Align parsed KiCadPad list with AST pad nodes.
        const auto ast_pads = fp_node.find_all("pad");
        std::size_t ast_cursor = 0;
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const auto& kpad = fp.pads[pi];
            const KiCadSExpr* pad_node = nullptr;
            while (ast_cursor < ast_pads.size()) {
                const auto* cand = ast_pads[ast_cursor++];
                if (cand->size() >= 4) {
                    pad_node = cand;
                    break;
                }
            }

            RefereePad rp;
            rp.pad_number = kpad.pad_number;
            rp.pad_type = kpad.pad_type;
            rp.pad_shape = kpad.pad_shape;
            rp.local_pos_um = kpad.local_position_um;
            rp.world_pos_um = kpad.position_um;
            rp.world_rot_deg = normalize_angle_deg(kpad.rotation_deg);
            rp.size_um = kpad.size_um;
            rp.copper_layers = kpad.copper_layers;
            std::sort(rp.copper_layers.begin(), rp.copper_layers.end());
            rp.copper_layers.erase(std::unique(rp.copper_layers.begin(), rp.copper_layers.end()),
                                   rp.copper_layers.end());
            rp.net_name = kpad.net_name;
            rp.source_index = pi;

            if (pad_node) {
                parse_pad_drill(*pad_node, rp.drill_shape, rp.drill_size_um, rp.drill_offset_um);
                if (const auto* rr = pad_node->find("roundrect_rratio"); rr && rr->size() >= 2 && !rr->items[1].is_list) {
                    double rv = 0.0;
                    if (parse_double_strict(rr->items[1].atom, rv)) rp.roundrect_rratio = rv;
                } else if (rp.pad_shape == "roundrect") {
                    rp.roundrect_rratio = 0.25;
                }
                if (const auto* cr = pad_node->find("chamfer_ratio"); cr && cr->size() >= 2 && !cr->items[1].is_list) {
                    double cv = 0.0;
                    if (parse_double_strict(cr->items[1].atom, cv)) rp.chamfer_ratio = cv;
                }
            } else if (rp.pad_shape == "roundrect") {
                rp.roundrect_rratio = 0.25;
            }

            // Ignore paste-only / mask-only non-copper apertures with no drill.
            const bool paste_or_non_copper_aperture =
                rp.copper_layers.empty() && rp.pad_type != "np_thru_hole" && rp.drill_shape == "none";
            if (paste_or_non_copper_aperture) continue;

            comp.pads.push_back(std::move(rp));
        }

        if (!seen_refs.insert(comp.reference).second) {
            dup_set.insert(comp.reference);
        } else {
            rb.by_ref[comp.reference] = rb.components.size();
        }
        rb.components.push_back(std::move(comp));
    }

    rb.duplicate_refs.assign(dup_set.begin(), dup_set.end());
    return rb;
}

// ---------------------------------------------------------------------------
// 2D Procrustes / Kabsch rigid fit and Hungarian bipartite assignment
// ---------------------------------------------------------------------------

Rigid2D make_pose_fallback(const RefereeComponent& in_comp, const RefereeComponent& out_comp,
                           int desired_det, const std::vector<Vec2>& p, const std::vector<Vec2>& q) {
    Rigid2D fit;
    fit.det = desired_det;
    if (desired_det > 0) {
        fit.q = kicad_rot_mat2(out_comp.rotation_deg - in_comp.rotation_deg);
    } else {
        fit.q = mul_mat2(mul_mat2(kicad_rot_mat2(out_comp.rotation_deg), flip_y_mat2()),
                         kicad_rot_mat2(-in_comp.rotation_deg));
    }
    if (!p.empty() && p.size() == q.size()) {
        Vec2 cp{0.0, 0.0};
        Vec2 cq{0.0, 0.0};
        for (std::size_t i = 0; i < p.size(); ++i) {
            cp = cp + p[i];
            cq = cq + q[i];
        }
        const double inv = 1.0 / static_cast<double>(p.size());
        cp = cp * inv;
        cq = cq * inv;
        fit.t = cq - fit.q.apply(cp);
        for (std::size_t i = 0; i < p.size(); ++i) {
            const double r = norm(fit.apply(p[i]) - q[i]);
            if (r > fit.max_residual_um) {
                fit.max_residual_um = r;
                fit.worst_index = i;
            }
        }
    } else {
        fit.t = out_comp.position_um - fit.q.apply(in_comp.position_um);
    }
    return fit;
}

Rigid2D fit_rigid_2d(const std::vector<Vec2>& p, const std::vector<Vec2>& q, int desired_det,
                     const RefereeComponent& in_comp, const RefereeComponent& out_comp) {
    const std::size_t n = p.size();
    if (n < 2 || q.size() != n) {
        return make_pose_fallback(in_comp, out_comp, desired_det, p, q);
    }

    Vec2 cp{0.0, 0.0};
    Vec2 cq{0.0, 0.0};
    for (std::size_t i = 0; i < n; ++i) {
        cp = cp + p[i];
        cq = cq + q[i];
    }
    const double inv_n = 1.0 / static_cast<double>(n);
    cp = cp * inv_n;
    cq = cq * inv_n;

    double spread2 = 0.0;
    double a_sum = 0.0;
    double b_sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 u = p[i] - cp;
        const Vec2 v = q[i] - cq;
        spread2 += dot(u, u);
        if (desired_det > 0) {
            a_sum += u.x * v.x + u.y * v.y;
            b_sum += u.x * v.y - u.y * v.x;
        } else {
            a_sum += u.x * v.x - u.y * v.y;
            b_sum += u.x * v.y + u.y * v.x;
        }
    }

    const double mag = std::sqrt(a_sum * a_sum + b_sum * b_sum);
    if (spread2 <= 1e-6 || mag <= 1e-12) {
        return make_pose_fallback(in_comp, out_comp, desired_det, p, q);
    }

    const double c = a_sum / mag;
    const double s = b_sum / mag;

    Rigid2D fit;
    fit.det = desired_det;
    if (desired_det > 0) {
        fit.q = {c, -s, s, c};
    } else {
        fit.q = {c, s, s, -c};
    }
    fit.t = cq - fit.q.apply(cp);

    for (std::size_t i = 0; i < n; ++i) {
        const double r = norm(fit.apply(p[i]) - q[i]);
        if (r > fit.max_residual_um) {
            fit.max_residual_um = r;
            fit.worst_index = i;
        }
    }
    return fit;
}

// Exact O(n^3) Hungarian algorithm for minimum-cost square assignment (deterministic).
std::vector<std::size_t> min_cost_assignment(const std::vector<std::vector<double>>& cost) {
    const std::size_t n = cost.size();
    if (n == 0) return {};
    if (n == 1) return {0};

    constexpr double kInf = 1e100;
    std::vector<double> u(n + 1, 0.0);
    std::vector<double> v(n + 1, 0.0);
    std::vector<std::size_t> p(n + 1, 0);
    std::vector<std::size_t> way(n + 1, 0);

    for (std::size_t i = 1; i <= n; ++i) {
        p[0] = i;
        std::size_t j0 = 0;
        std::vector<double> minv(n + 1, kInf);
        std::vector<bool> used(n + 1, false);
        do {
            used[j0] = true;
            const std::size_t i0 = p[j0];
            double delta = kInf;
            std::size_t j1 = 0;
            for (std::size_t j = 1; j <= n; ++j) {
                if (used[j]) continue;
                const double cur = cost[i0 - 1][j - 1] - u[i0] - v[j];
                if (cur < minv[j]) {
                    minv[j] = cur;
                    way[j] = j0;
                }
                if (minv[j] < delta) {
                    delta = minv[j];
                    j1 = j;
                }
            }
            for (std::size_t j = 0; j <= n; ++j) {
                if (used[j]) {
                    u[p[j]] += delta;
                    v[j] -= delta;
                } else {
                    minv[j] -= delta;
                }
            }
            j0 = j1;
        } while (p[j0] != 0);

        do {
            const std::size_t j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0 != 0);
    }

    std::vector<std::size_t> assign(n, 0);
    for (std::size_t j = 1; j <= n; ++j) {
        if (p[j] >= 1 && p[j] <= n) {
            assign[p[j] - 1] = j - 1;
        }
    }
    return assign;
}

struct MatchedPadPair {
    std::size_t in_idx = 0;
    std::size_t out_idx = 0;
    std::size_t group_slot = 0;
};

// Build deterministic pad pairing for a given candidate determinant (+1 or -1).
std::vector<MatchedPadPair> pair_component_pads(
    const RefereeComponent& in_comp, const RefereeComponent& out_comp,
    const std::map<std::string, std::vector<std::size_t>>& in_groups,
    const std::map<std::string, std::vector<std::size_t>>& out_groups,
    int desired_det) {
    // Seed transform from uniquely-numbered pads if at least 2 exist.
    std::vector<Vec2> seed_p;
    std::vector<Vec2> seed_q;
    for (const auto& [num, idxs] : in_groups) {
        if (idxs.size() != 1) continue;
        const auto oit = out_groups.find(num);
        if (oit == out_groups.end() || oit->second.size() != 1) continue;
        seed_p.push_back(in_comp.pads[idxs[0]].world_pos_um);
        seed_q.push_back(out_comp.pads[oit->second[0]].world_pos_um);
    }
    const Rigid2D seed = fit_rigid_2d(seed_p, seed_q, desired_det, in_comp, out_comp);

    std::vector<MatchedPadPair> pairs;
    for (const auto& [num, in_idxs] : in_groups) {
        const auto oit = out_groups.find(num);
        if (oit == out_groups.end() || oit->second.size() != in_idxs.size()) continue;
        const auto& out_idxs = oit->second;
        const std::size_t m = in_idxs.size();
        if (m == 1) {
            pairs.push_back({in_idxs[0], out_idxs[0], 0});
            continue;
        }
        std::vector<std::vector<double>> cost(m, std::vector<double>(m, 0.0));
        for (std::size_t r = 0; r < m; ++r) {
            const Vec2 pred = seed.apply(in_comp.pads[in_idxs[r]].world_pos_um);
            for (std::size_t c = 0; c < m; ++c) {
                cost[r][c] = norm(pred - out_comp.pads[out_idxs[c]].world_pos_um);
            }
        }
        const auto assign = min_cost_assignment(cost);
        for (std::size_t r = 0; r < m; ++r) {
            pairs.push_back({in_idxs[r], out_idxs[assign[r]], r});
        }
    }
    return pairs;
}

// ---------------------------------------------------------------------------
// Geometry helpers for courtyards, outlines, and cutouts
// ---------------------------------------------------------------------------

Shape transform_shape(const Shape& s, const Rigid2D& tf) {
    if (s.kind == Shape::Kind::Circle) {
        return Shape::circle(tf.apply(s.a), s.r);
    }
    if (s.kind == Shape::Kind::Capsule) {
        return Shape::capsule(tf.apply(s.a), tf.apply(s.b), s.r);
    }
    std::vector<Vec2> pts;
    pts.reserve(s.pts.size());
    for (const Vec2& p : s.pts) pts.push_back(tf.apply(p));
    return Shape::polygon(std::move(pts));
}

double shape_perimeter_um(const Shape& s) {
    if (s.kind == Shape::Kind::Circle) {
        return 2.0 * kPi * s.r;
    }
    if (s.kind == Shape::Kind::Capsule) {
        return 2.0 * norm(s.b - s.a) + 2.0 * kPi * s.r;
    }
    double perim = 0.0;
    const std::size_t n = s.pts.size();
    for (std::size_t i = 0; i < n; ++i) {
        perim += norm(s.pts[(i + 1) % n] - s.pts[i]);
    }
    return perim;
}

std::vector<Vec2> sample_shape_boundary(const Shape& s) {
    std::vector<Vec2> pts;
    if (s.kind == Shape::Kind::Circle) {
        constexpr int kSteps = 16;
        pts.reserve(kSteps);
        for (int i = 0; i < kSteps; ++i) {
            const double ang = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kSteps);
            pts.push_back({s.a.x + s.r * std::cos(ang), s.a.y + s.r * std::sin(ang)});
        }
        return pts;
    }
    if (s.kind == Shape::Kind::Capsule) {
        pts.push_back(s.a);
        pts.push_back(s.b);
        pts.push_back((s.a + s.b) * 0.5);
        return pts;
    }
    const std::size_t n = s.pts.size();
    pts.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p0 = s.pts[i];
        const Vec2 p1 = s.pts[(i + 1) % n];
        pts.push_back(p0);
        pts.push_back((p0 + p1) * 0.5);
    }
    return pts;
}

double min_dist_to_shapes(Vec2 p, const std::vector<Shape>& shapes) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& s : shapes) {
        const double d = dist_point_shape(p, s);
        if (d < best) best = d;
        if (best <= 0.0) return 0.0;
    }
    return best;
}

double dist_point_to_shape_boundary(Vec2 p, const Shape& s) {
    if (s.kind == Shape::Kind::Circle) {
        return std::abs(norm(p - s.a) - s.r);
    }
    if (s.kind == Shape::Kind::Capsule) {
        return std::abs(dist_point_segment(p, s.a, s.b) - s.r);
    }
    if (s.pts.empty()) return std::numeric_limits<double>::infinity();
    return dist_point_polyline_closed(p, s.pts);
}

double min_dist_to_boundaries(Vec2 p, const std::vector<Shape>& shapes) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& s : shapes) {
        const double d = dist_point_to_shape_boundary(p, s);
        if (d < best) best = d;
        if (best <= 0.0) return 0.0;
    }
    return best;
}

bool courtyard_preserved_under(const PlacementCourtyard& cy_in, const PlacementCourtyard& cy_out,
                               const Rigid2D& tf, double geom_tol_um,
                               double& out_area_in, double& out_area_out, double& out_max_uncovered) {
    std::vector<Shape> expected;
    expected.reserve(cy_in.shapes_world.size());
    double perim_in = 0.0;
    for (const auto& s : cy_in.shapes_world) {
        Shape ts = transform_shape(s, tf);
        perim_in += shape_perimeter_um(ts);
        expected.push_back(std::move(ts));
    }
    out_area_in = solid_union_area(expected);
    out_area_out = solid_union_area(cy_out.shapes_world);
    out_max_uncovered = 0.0;

    for (const auto& es : expected) {
        for (const Vec2& pt : sample_shape_boundary(es)) {
            const double d = min_dist_to_shapes(pt, cy_out.shapes_world);
            if (d > out_max_uncovered) out_max_uncovered = d;
        }
    }

    const double area_tol = std::max(10.0, perim_in * geom_tol_um * 1.1);
    if (out_area_out + area_tol < out_area_in) return false;
    if (out_max_uncovered > geom_tol_um + kZeroGap) return false;
    return true;
}

bool regions_match_within(const std::vector<Shape>& a, const std::vector<Shape>& b,
                          double geom_tol_um, double& out_sym_diff, double& out_max_dist) {
    out_sym_diff = 0.0;
    out_max_dist = 0.0;
    if (a.empty() && b.empty()) return true;
    if (a.empty() != b.empty()) {
        out_sym_diff = solid_union_area(a.empty() ? b : a);
        out_max_dist = std::numeric_limits<double>::infinity();
        return false;
    }

    const double area_a = solid_union_area(a);
    const double area_b = solid_union_area(b);
    std::vector<Shape> both;
    both.reserve(a.size() + b.size());
    both.insert(both.end(), a.begin(), a.end());
    both.insert(both.end(), b.begin(), b.end());
    const double area_u = solid_union_area(both);
    out_sym_diff = std::max(0.0, 2.0 * area_u - area_a - area_b);

    double perim = 0.0;
    for (const auto& s : a) {
        perim += shape_perimeter_um(s);
        for (const Vec2& pt : sample_shape_boundary(s)) {
            const double d = min_dist_to_boundaries(pt, b);
            if (d > out_max_dist) out_max_dist = d;
        }
    }
    for (const auto& s : b) {
        for (const Vec2& pt : sample_shape_boundary(s)) {
            const double d = min_dist_to_boundaries(pt, a);
            if (d > out_max_dist) out_max_dist = d;
        }
    }

    const double area_tol = std::max(10.0, perim * geom_tol_um * 1.5);
    return out_sym_diff <= area_tol && out_max_dist <= geom_tol_um + kZeroGap;
}

double compute_courtyard_overlap_area(const PlacementCourtyard& a, const PlacementCourtyard& b) {
    if (a.empty() || b.empty()) return 0.0;
    if (a.bbox_um.x1 <= b.bbox_um.x0 + kZeroGap || b.bbox_um.x1 <= a.bbox_um.x0 + kZeroGap ||
        a.bbox_um.y1 <= b.bbox_um.y0 + kZeroGap || b.bbox_um.y1 <= a.bbox_um.y0 + kZeroGap) {
        return 0.0;
    }
    const double area_a = solid_union_area(a.shapes_world);
    const double area_b = solid_union_area(b.shapes_world);
    if (area_a <= 0.0 || area_b <= 0.0) return 0.0;
    std::vector<Shape> both;
    both.reserve(a.shapes_world.size() + b.shapes_world.size());
    both.insert(both.end(), a.shapes_world.begin(), a.shapes_world.end());
    both.insert(both.end(), b.shapes_world.begin(), b.shapes_world.end());
    const double area_u = solid_union_area(both);
    return std::max(0.0, area_a + area_b - area_u);
}

std::vector<std::string> flip_copper_layers(const std::vector<std::string>& layers,
                                            const std::vector<std::string>& board_copper) {
    std::vector<std::string> out;
    out.reserve(layers.size());
    const std::size_t n = board_copper.size();
    for (const auto& l : layers) {
        auto it = std::find(board_copper.begin(), board_copper.end(), l);
        if (it != board_copper.end() && n >= 2) {
            const std::size_t idx = static_cast<std::size_t>(it - board_copper.begin());
            out.push_back(board_copper[n - 1 - idx]);
        } else if (l == "F.Cu") {
            out.push_back("B.Cu");
        } else if (l == "B.Cu") {
            out.push_back("F.Cu");
        } else {
            out.push_back(l);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::string join_strings(const std::vector<std::string>& items, std::string_view sep = ",") {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

// ---------------------------------------------------------------------------
// Strict JSON helpers for ECO allow-list parsing
// ---------------------------------------------------------------------------

const detail::JsonValue* find_obj_field(const detail::JsonValue& obj, const std::string& key) {
    auto it = obj.obj_val.find(key);
    return it == obj.obj_val.end() ? nullptr : &it->second;
}

std::string require_json_string(const detail::JsonValue& obj, const std::string& key,
                                const std::string& context) {
    const auto* val = find_obj_field(obj, key);
    if (!val || val->kind != detail::JsonValue::Kind::String) {
        throw std::invalid_argument("ECO JSON " + context + ": missing string field '" + key + "'");
    }
    return val->str_val;
}

}  // namespace

// ---------------------------------------------------------------------------
// ECO JSON parser (Item 70 pin swaps and Item 125 equal-part swaps)
// ---------------------------------------------------------------------------

EcoSwapAllowList parse_eco_swap_json(std::string_view json_text) {
    detail::StrictJsonParser parser(json_text);
    detail::JsonValue root;
    std::string err;
    if (!parser.parse(root, err)) {
        throw std::invalid_argument("ECO JSON parse error: " + err);
    }
    if (root.kind != detail::JsonValue::Kind::Object) {
        throw std::invalid_argument("ECO JSON root must be an object");
    }

    EcoSwapAllowList out;
    const auto* sv = find_obj_field(root, "schema_version");
    if (!sv || sv->kind != detail::JsonValue::Kind::Number ||
        std::abs(sv->num_val - 1.0) > 1e-9) {
        throw std::invalid_argument("ECO JSON requires schema_version = 1");
    }
    out.schema_version = 1;

    bool has_final_assignments = false;
    if (const auto* fa = find_obj_field(root, "final_assignments")) {
        if (fa->kind != detail::JsonValue::Kind::Array) {
            throw std::invalid_argument("ECO JSON 'final_assignments' must be an array");
        }
        has_final_assignments = !fa->arr_val.empty();
        for (std::size_t i = 0; i < fa->arr_val.size(); ++i) {
            const auto& elem = fa->arr_val[i];
            if (elem.kind != detail::JsonValue::Kind::Object) {
                throw std::invalid_argument("ECO JSON final_assignments[" + std::to_string(i) + "] must be an object");
            }
            EcoPinAssignment a;
            a.ref = require_json_string(elem, "ref", "final_assignments[" + std::to_string(i) + "]");
            a.pad = require_json_string(elem, "pad", "final_assignments[" + std::to_string(i) + "]");
            a.old_net = require_json_string(elem, "old_net", "final_assignments[" + std::to_string(i) + "]");
            a.new_net = require_json_string(elem, "new_net", "final_assignments[" + std::to_string(i) + "]");
            out.pin_assignments.push_back(std::move(a));
        }
    }

    if (const auto* ps = find_obj_field(root, "part_swaps")) {
        if (ps->kind != detail::JsonValue::Kind::Array) {
            throw std::invalid_argument("ECO JSON 'part_swaps' must be an array");
        }
        for (std::size_t i = 0; i < ps->arr_val.size(); ++i) {
            const auto& elem = ps->arr_val[i];
            if (elem.kind != detail::JsonValue::Kind::Object) {
                throw std::invalid_argument("ECO JSON part_swaps[" + std::to_string(i) + "] must be an object");
            }
            const std::string ctx = "part_swaps[" + std::to_string(i) + "]";
            EcoPartSwap swap;
            if (const auto* g = find_obj_field(elem, "group"); g && g->kind == detail::JsonValue::Kind::String) {
                swap.group = g->str_val;
            }
            swap.ref_a = require_json_string(elem, "ref_a", ctx);
            swap.ref_b = require_json_string(elem, "ref_b", ctx);
            if (const auto* sn = find_obj_field(elem, "swap_nets")) {
                if (sn->kind != detail::JsonValue::Kind::Bool) {
                    throw std::invalid_argument("ECO JSON " + ctx + ": 'swap_nets' must be boolean");
                }
                swap.swap_nets = sn->bool_val;
            }
            out.part_swaps.push_back(std::move(swap));
        }
    }

    if (const auto* sw = find_obj_field(root, "swaps")) {
        if (sw->kind != detail::JsonValue::Kind::Array) {
            throw std::invalid_argument("ECO JSON 'swaps' must be an array");
        }
        // Compose sequential swaps into final assignments when final_assignments was not supplied,
        // and also recognize Item 125 part-swap objects {ref_a, ref_b} without pad_a/pad_b.
        struct ComposedNet {
            std::string initial_old;
            std::string current_net;
        };
        std::map<std::pair<std::string, std::string>, ComposedNet> composed;
        for (std::size_t i = 0; i < sw->arr_val.size(); ++i) {
            const auto& elem = sw->arr_val[i];
            if (elem.kind != detail::JsonValue::Kind::Object) {
                throw std::invalid_argument("ECO JSON swaps[" + std::to_string(i) + "] must be an object");
            }
            const std::string ctx = "swaps[" + std::to_string(i) + "]";
            const bool has_pad_a = find_obj_field(elem, "pad_a") != nullptr;
            const bool has_ref_a = find_obj_field(elem, "ref_a") != nullptr;
            const bool has_ref_b = find_obj_field(elem, "ref_b") != nullptr;

            if (!has_pad_a && has_ref_a && has_ref_b) {
                EcoPartSwap swap;
                if (const auto* g = find_obj_field(elem, "group"); g && g->kind == detail::JsonValue::Kind::String) {
                    swap.group = g->str_val;
                }
                swap.ref_a = require_json_string(elem, "ref_a", ctx);
                swap.ref_b = require_json_string(elem, "ref_b", ctx);
                if (const auto* sn = find_obj_field(elem, "swap_nets")) {
                    if (sn->kind != detail::JsonValue::Kind::Bool) {
                        throw std::invalid_argument("ECO JSON " + ctx + ": 'swap_nets' must be boolean");
                    }
                    swap.swap_nets = sn->bool_val;
                }
                out.part_swaps.push_back(std::move(swap));
                continue;
            }

            if (has_final_assignments) continue;

            const std::string ref_a = has_ref_a ? require_json_string(elem, "ref_a", ctx)
                                                : require_json_string(elem, "ref", ctx);
            const std::string ref_b = has_ref_b ? require_json_string(elem, "ref_b", ctx) : ref_a;
            const std::string pad_a = require_json_string(elem, "pad_a", ctx);
            const std::string old_a = require_json_string(elem, "old_net_a", ctx);
            const std::string new_a = require_json_string(elem, "new_net_a", ctx);
            const std::string pad_b = require_json_string(elem, "pad_b", ctx);
            const std::string old_b = require_json_string(elem, "old_net_b", ctx);
            const std::string new_b = require_json_string(elem, "new_net_b", ctx);

            auto apply_step = [&](const std::string& ref, const std::string& pad,
                                  const std::string& old_net, const std::string& new_net) {
                const auto key = std::make_pair(ref, pad);
                auto it = composed.find(key);
                if (it == composed.end()) {
                    composed[key] = {old_net, new_net};
                } else {
                    if (it->second.current_net != old_net) {
                        throw std::invalid_argument("ECO JSON " + ctx + ": inconsistent chained old_net for " +
                                                    ref + "." + pad);
                    }
                    it->second.current_net = new_net;
                }
            };
            apply_step(ref_a, pad_a, old_a, new_a);
            apply_step(ref_b, pad_b, old_b, new_b);
        }
        if (!has_final_assignments) {
            for (const auto& [key, state] : composed) {
                out.pin_assignments.push_back({key.first, key.second, state.initial_old, state.current_net});
            }
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// InputRefereeReport methods
// ---------------------------------------------------------------------------

bool InputRefereeReport::has_code(std::string_view code) const {
    for (const auto& v : violations) {
        if (v.code == code) return true;
    }
    return false;
}

std::string InputRefereeReport::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << schema_version << ",\n";
    os << "  \"passed\": " << (passed ? "true" : "false") << ",\n";
    os << "  \"components_checked\": " << components_checked << ",\n";
    os << "  \"copper_pads_checked\": " << copper_pads_checked << ",\n";
    os << "  \"zones_checked\": " << zones_checked << ",\n";
    os << "  \"eco_swaps_applied\": " << eco_swaps_applied << ",\n";
    os << "  \"violation_count\": " << violations.size() << ",\n";
    os << "  \"violations\": [";
    if (!violations.empty()) os << "\n";
    for (std::size_t i = 0; i < violations.size(); ++i) {
        const auto& v = violations[i];
        os << "    {"
           << "\"code\": " << escape_json(v.code)
           << ", \"object\": " << escape_json(v.object)
           << ", \"detail\": " << escape_json(v.detail)
           << "}" << (i + 1 < violations.size() ? "," : "") << "\n";
    }
    os << (violations.empty() ? "],\n" : "  ],\n");
    os << "  \"zone_drifts\": [";
    if (!zone_drifts.empty()) os << "\n";
    for (std::size_t i = 0; i < zone_drifts.size(); ++i) {
        const auto& zd = zone_drifts[i];
        os << "    {"
           << "\"code\": " << escape_json(zd.code)
           << ", \"kind\": " << escape_json(zone_drift_kind_name(zd.kind))
           << ", \"net\": " << escape_json(zd.net_name)
           << ", \"zone\": " << escape_json(zd.zone_label)
           << ", \"detail\": " << escape_json(zd.detail)
           << "}" << (i + 1 < zone_drifts.size() ? "," : "") << "\n";
    }
    os << (zone_drifts.empty() ? "],\n" : "  ],\n");
    os << "  \"component_fits\": [";
    if (!component_fits.empty()) os << "\n";
    for (std::size_t i = 0; i < component_fits.size(); ++i) {
        const auto& f = component_fits[i];
        os << "    {"
           << "\"reference\": " << escape_json(f.reference)
           << ", \"side_flipped\": " << (f.side_flipped ? "true" : "false")
           << ", \"determinant\": " << f.determinant
           << ", \"max_pad_residual_um\": " << fmt_num(f.max_pad_residual_um, 3)
           << ", \"copper_pad_count\": " << f.copper_pad_count
           << "}" << (i + 1 < component_fits.size() ? "," : "") << "\n";
    }
    os << (component_fits.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

// ---------------------------------------------------------------------------
// Core board-integrity referee
// ---------------------------------------------------------------------------

InputRefereeReport verify_board_against_input(const KiCadPcb& reference_input,
                                              const KiCadPcb& candidate_output,
                                              const InputRefereeOptions& options) {
    InputRefereeReport report;
    auto add_violation = [&](const char* code, std::string object, std::string detail) {
        report.passed = false;
        report.violations.push_back({code, std::move(object), std::move(detail)});
    };

    const RefereeBoard in_b = extract_referee_board(reference_input);
    const RefereeBoard out_b = extract_referee_board(candidate_output);

    const std::set<std::string> fixed_set(options.fixed_refs.begin(), options.fixed_refs.end());
    const std::set<std::string> top_only_set(options.top_only_refs.begin(), options.top_only_refs.end());
    const bool global_top_only = options.top_only || in_b.board_top_only;

    // -----------------------------------------------------------------------
    // Invariant 1: Exact copper layer count/order and component reference set
    // -----------------------------------------------------------------------
    if (in_b.copper_layers != out_b.copper_layers) {
        add_violation(kRefCodeCopperLayerCount, "layers",
                      "Copper layers changed from [" + join_strings(in_b.copper_layers) +
                          "] (" + std::to_string(in_b.copper_layers.size()) + ") to [" +
                          join_strings(out_b.copper_layers) + "] (" +
                          std::to_string(out_b.copper_layers.size()) + ").");
    }

    for (const auto& dup : in_b.duplicate_refs) {
        add_violation(kRefCodeDuplicateReference, dup,
                      "Reference input board has duplicate footprint reference '" + dup + "'.");
    }
    for (const auto& dup : out_b.duplicate_refs) {
        add_violation(kRefCodeDuplicateReference, dup,
                      "Candidate output board has duplicate footprint reference '" + dup + "'.");
    }

    std::vector<std::string> common_refs;
    for (const auto& [ref, idx] : in_b.by_ref) {
        (void)idx;
        if (!out_b.by_ref.contains(ref)) {
            add_violation(kRefCodeComponentMissing, ref,
                          "Component '" + ref + "' is absent from the candidate board.");
        } else {
            common_refs.push_back(ref);
        }
    }
    for (const auto& [ref, idx] : out_b.by_ref) {
        (void)idx;
        if (!in_b.by_ref.contains(ref)) {
            add_violation(kRefCodeComponentExtra, ref,
                          "Component '" + ref + "' is not in the reference input board.");
        }
    }

    // Track matched copper pad nets for Invariant 6.
    struct PadKey {
        std::string ref;
        std::string pad;
        std::size_t slot = 0;

        bool operator<(const PadKey& o) const {
            return std::tie(ref, pad, slot) < std::tie(o.ref, o.pad, o.slot);
        }
        bool operator==(const PadKey& o) const = default;
    };

    std::map<PadKey, std::string> expected_nets;
    std::map<PadKey, std::string> actual_nets;
    std::map<std::string, std::map<std::string, std::vector<std::size_t>>> ref_pad_slots;

    // -----------------------------------------------------------------------
    // Invariants 2, 3 (preservation), and 4: Per-component checks
    // -----------------------------------------------------------------------
    for (const auto& ref : common_refs) {
        ++report.components_checked;
        const auto& in_comp = in_b.components[in_b.by_ref.at(ref)];
        const auto& out_comp = out_b.components[out_b.by_ref.at(ref)];
        const bool side_flipped = (in_comp.side != out_comp.side);
        const int expected_det = side_flipped ? -1 : 1;

        // Invariant 4a: Allowed assembly side (top-only when declared).
        const bool part_top_only = global_top_only || in_comp.top_only || top_only_set.contains(ref);
        if (part_top_only && out_comp.side == PlacementSide::Back) {
            add_violation(kRefCodeAssemblySideViolation, ref,
                          "Component '" + ref + "' is on B.Cu but top-only assembly is required.");
        }

        // Invariant 4b: Locked or fixed component pose check.
        const bool part_locked = in_comp.locked || fixed_set.contains(ref);
        bool locked_reported = false;
        if (part_locked) {
            const double pos_delta = norm(out_comp.position_um - in_comp.position_um);
            const double ang_delta = angular_diff_deg(out_comp.rotation_deg, in_comp.rotation_deg);
            if (side_flipped || pos_delta > options.locked_pos_tol_um + kZeroGap ||
                ang_delta > options.locked_angle_tol_deg + 1e-9) {
                locked_reported = true;
                add_violation(kRefCodeLockedPartMoved, ref,
                              "Locked component '" + ref + "' moved: position delta " +
                                  fmt_num(pos_delta, 3) + " um (limit " +
                                  fmt_num(options.locked_pos_tol_um, 3) + " um), angle delta " +
                                  fmt_num(ang_delta, 4) + " deg (limit " +
                                  fmt_num(options.locked_angle_tol_deg, 4) + " deg)" +
                                  (side_flipped ? ", side changed." : "."));
            }
        }

        // Group non-paste pads by pad number.
        std::map<std::string, std::vector<std::size_t>> in_groups;
        std::map<std::string, std::vector<std::size_t>> out_groups;
        for (std::size_t i = 0; i < in_comp.pads.size(); ++i) {
            in_groups[in_comp.pads[i].pad_number].push_back(i);
        }
        for (std::size_t i = 0; i < out_comp.pads.size(); ++i) {
            out_groups[out_comp.pads[i].pad_number].push_back(i);
        }

        bool pad_multiset_ok = true;
        for (const auto& [pnum, idxs] : in_groups) {
            const auto oit = out_groups.find(pnum);
            const std::size_t out_count = (oit == out_groups.end()) ? 0 : oit->second.size();
            if (out_count < idxs.size()) {
                pad_multiset_ok = false;
                add_violation(kRefCodePadMissing, ref + "." + pnum,
                              "Pad '" + pnum + "' count fell from " + std::to_string(idxs.size()) +
                                  " to " + std::to_string(out_count) + ".");
            } else if (out_count > idxs.size()) {
                pad_multiset_ok = false;
                add_violation(kRefCodePadExtra, ref + "." + pnum,
                              "Pad '" + pnum + "' count rose from " + std::to_string(idxs.size()) +
                                  " to " + std::to_string(out_count) + ".");
            }
        }
        for (const auto& [pnum, idxs] : out_groups) {
            if (!in_groups.contains(pnum)) {
                pad_multiset_ok = false;
                add_violation(kRefCodePadExtra, ref + "." + pnum,
                              "Pad '" + pnum + "' (" + std::to_string(idxs.size()) +
                                  ") is not in the reference input footprint.");
            }
        }

        Rigid2D best_fit = make_pose_fallback(in_comp, out_comp, expected_det, {}, {});
        Rigid2D alt_fit = make_pose_fallback(in_comp, out_comp, -expected_det, {}, {});
        bool component_mirrored = false;

        if (pad_multiset_ok && !in_comp.pads.empty()) {
            const auto pairs = pair_component_pads(in_comp, out_comp, in_groups, out_groups, expected_det);
            std::vector<Vec2> p_pts;
            std::vector<Vec2> q_pts;
            p_pts.reserve(pairs.size());
            q_pts.reserve(pairs.size());
            for (const auto& pr : pairs) {
                p_pts.push_back(in_comp.pads[pr.in_idx].world_pos_um);
                q_pts.push_back(out_comp.pads[pr.out_idx].world_pos_um);
            }
            best_fit = fit_rigid_2d(p_pts, q_pts, expected_det, in_comp, out_comp);

            // Also compute opposite-determinant fit to classify unintended mirroring.
            const auto alt_pairs = pair_component_pads(in_comp, out_comp, in_groups, out_groups, -expected_det);
            std::vector<Vec2> ap_pts;
            std::vector<Vec2> aq_pts;
            ap_pts.reserve(alt_pairs.size());
            aq_pts.reserve(alt_pairs.size());
            for (const auto& pr : alt_pairs) {
                ap_pts.push_back(in_comp.pads[pr.in_idx].world_pos_um);
                aq_pts.push_back(out_comp.pads[pr.out_idx].world_pos_um);
            }
            alt_fit = fit_rigid_2d(ap_pts, aq_pts, -expected_det, in_comp, out_comp);

            report.component_fits.push_back(
                {ref, side_flipped, expected_det, best_fit.max_residual_um, pairs.size()});

            if (best_fit.max_residual_um > options.pad_pose_tol_um + kZeroGap) {
                if (alt_fit.max_residual_um <= options.pad_pose_tol_um + kZeroGap) {
                    component_mirrored = true;
                    add_violation(kRefCodeFootprintMirrored, ref,
                                  "Footprint '" + ref + "' fits a det=" + std::to_string(-expected_det) +
                                      " reflection (residual " + fmt_num(alt_fit.max_residual_um, 3) +
                                      " um) instead of expected det=" + std::to_string(expected_det) +
                                      " (residual " + fmt_num(best_fit.max_residual_um, 3) + " um).");
                } else {
                    const std::string worst_pad =
                        best_fit.worst_index < pairs.size()
                            ? in_comp.pads[pairs[best_fit.worst_index].in_idx].pad_number
                            : "";
                    add_violation(kRefCodePadPoseMismatch,
                                  worst_pad.empty() ? ref : ref + "." + worst_pad,
                                  "Rigid pad-pose residual " + fmt_num(best_fit.max_residual_um, 3) +
                                      " um exceeds limit " + fmt_num(options.pad_pose_tol_um, 3) + " um.");
                }
            }

            // Per-pad geometry, drill, corner-radius, plating, copper layer mask, and locked pad world pose.
            constexpr double kAxisSinTol = 0.002;  // ~0.115 deg
            for (const auto& pr : pairs) {
                ++report.copper_pads_checked;
                const auto& pin = in_comp.pads[pr.in_idx];
                const auto& pout = out_comp.pads[pr.out_idx];
                const std::string pad_obj = ref + "." + pin.pad_number;

                if (part_locked && !locked_reported) {
                    const double pad_move = norm(pout.world_pos_um - pin.world_pos_um);
                    if (pad_move > options.locked_pos_tol_um + kZeroGap) {
                        locked_reported = true;
                        add_violation(kRefCodeLockedPartMoved, pad_obj,
                                      "Locked component pad '" + pad_obj + "' moved by " +
                                          fmt_num(pad_move, 3) + " um (limit " +
                                          fmt_num(options.locked_pos_tol_um, 3) + " um).");
                    }
                }

                // Record copper pad nets for Invariant 6.
                if (pin.has_copper() || pout.has_copper()) {
                    const PadKey pk{ref, pin.pad_number, pr.group_slot};
                    expected_nets[pk] = pin.net_name;
                    actual_nets[pk] = pout.net_name;
                    ref_pad_slots[ref][pin.pad_number].push_back(pr.group_slot);
                }

                if (pin.pad_type != pout.pad_type) {
                    add_violation(kRefCodePadPlating, pad_obj,
                                  "Pad type/plating changed from '" + pin.pad_type + "' to '" +
                                      pout.pad_type + "'.");
                }
                if (pin.pad_shape != pout.pad_shape) {
                    add_violation(kRefCodePadShape, pad_obj,
                                  "Pad shape changed from '" + pin.pad_shape + "' to '" +
                                      pout.pad_shape + "'.");
                }

                // Expected vs actual pad local axes in world frame.
                const Vec2 ex_in = kicad_rot_vec({1.0, 0.0}, pin.world_rot_deg);
                const Vec2 ex_exp = best_fit.q.apply(ex_in);
                const Vec2 ex_out = kicad_rot_vec({1.0, 0.0}, pout.world_rot_deg);
                const Vec2 ey_out = kicad_rot_vec({0.0, 1.0}, pout.world_rot_deg);
                const bool axes_parallel = std::abs(dot(ex_exp, ey_out)) <= kAxisSinTol;
                const bool axes_perp = std::abs(dot(ex_exp, ex_out)) <= kAxisSinTol;

                // Pad size and orientation check.
                bool size_ok = false;
                if (pin.pad_shape == "circle" && pout.pad_shape == "circle") {
                    size_ok = std::abs(pin.size_um.x - pout.size_um.x) <= options.geometry_tol_um + kZeroGap &&
                              std::abs(pin.size_um.y - pout.size_um.y) <= options.geometry_tol_um + kZeroGap;
                } else if (axes_parallel) {
                    size_ok = std::abs(pin.size_um.x - pout.size_um.x) <= options.geometry_tol_um + kZeroGap &&
                              std::abs(pin.size_um.y - pout.size_um.y) <= options.geometry_tol_um + kZeroGap;
                } else if (axes_perp &&
                           (pin.pad_shape == "rect" || pin.pad_shape == "oval" || pin.pad_shape == "roundrect")) {
                    size_ok = std::abs(pin.size_um.x - pout.size_um.y) <= options.geometry_tol_um + kZeroGap &&
                              std::abs(pin.size_um.y - pout.size_um.x) <= options.geometry_tol_um + kZeroGap;
                }
                if (!size_ok) {
                    add_violation(kRefCodePadSize, pad_obj,
                                  "Pad size/orientation changed from " + fmt_num(pin.size_um.x, 2) + "x" +
                                      fmt_num(pin.size_um.y, 2) + " um (rot " + fmt_num(pin.world_rot_deg, 2) +
                                      " deg) to " + fmt_num(pout.size_um.x, 2) + "x" +
                                      fmt_num(pout.size_um.y, 2) + " um (rot " + fmt_num(pout.world_rot_deg, 2) +
                                      " deg).");
                }

                // Corner radius (roundrect_rratio / chamfer_ratio).
                if (pin.pad_shape == "roundrect" && pout.pad_shape == "roundrect") {
                    const double r_in = pin.roundrect_rratio * std::min(pin.size_um.x, pin.size_um.y);
                    const double r_out = pout.roundrect_rratio * std::min(pout.size_um.x, pout.size_um.y);
                    if (std::abs(pin.roundrect_rratio - pout.roundrect_rratio) > options.ratio_tol + 1e-9 ||
                        std::abs(r_in - r_out) > options.geometry_tol_um + kZeroGap) {
                        add_violation(kRefCodePadCornerRadius, pad_obj,
                                      "Roundrect corner ratio changed from " + fmt_num(pin.roundrect_rratio, 4) +
                                          " (" + fmt_num(r_in, 2) + " um) to " + fmt_num(pout.roundrect_rratio, 4) +
                                          " (" + fmt_num(r_out, 2) + " um).");
                    }
                }
                if (pin.chamfer_ratio.has_value() != pout.chamfer_ratio.has_value() ||
                    (pin.chamfer_ratio && pout.chamfer_ratio &&
                     std::abs(*pin.chamfer_ratio - *pout.chamfer_ratio) > options.ratio_tol + 1e-9)) {
                    add_violation(kRefCodePadCornerRadius, pad_obj,
                                  "Pad chamfer_ratio changed on '" + pad_obj + "'.");
                }

                // Drill shape, size, oval orientation, and world drill offset.
                bool drill_ok = true;
                std::string drill_msg;
                if (pin.drill_shape != pout.drill_shape) {
                    drill_ok = false;
                    drill_msg = "Drill shape changed from '" + pin.drill_shape + "' to '" + pout.drill_shape + "'.";
                } else if (pin.drill_shape == "circle") {
                    if (std::abs(pin.drill_size_um.x - pout.drill_size_um.x) > options.geometry_tol_um + kZeroGap) {
                        drill_ok = false;
                        drill_msg = "Drill diameter changed from " + fmt_num(pin.drill_size_um.x, 2) +
                                    " um to " + fmt_num(pout.drill_size_um.x, 2) + " um.";
                    }
                } else if (pin.drill_shape == "oval") {
                    bool oval_ok = false;
                    if (axes_parallel) {
                        oval_ok = std::abs(pin.drill_size_um.x - pout.drill_size_um.x) <= options.geometry_tol_um + kZeroGap &&
                                  std::abs(pin.drill_size_um.y - pout.drill_size_um.y) <= options.geometry_tol_um + kZeroGap;
                    } else if (axes_perp) {
                        oval_ok = std::abs(pin.drill_size_um.x - pout.drill_size_um.y) <= options.geometry_tol_um + kZeroGap &&
                                  std::abs(pin.drill_size_um.y - pout.drill_size_um.x) <= options.geometry_tol_um + kZeroGap;
                    }
                    if (!oval_ok) {
                        drill_ok = false;
                        drill_msg = "Oval drill size or orientation changed from " +
                                    fmt_num(pin.drill_size_um.x, 2) + "x" + fmt_num(pin.drill_size_um.y, 2) +
                                    " um to " + fmt_num(pout.drill_size_um.x, 2) + "x" +
                                    fmt_num(pout.drill_size_um.y, 2) + " um.";
                    }
                }
                if (drill_ok && (pin.drill_shape != "none" || pout.drill_shape != "none")) {
                    const Vec2 off_in_world = kicad_rot_vec(pin.drill_offset_um, pin.world_rot_deg);
                    const Vec2 off_exp_world = best_fit.q.apply(off_in_world);
                    const Vec2 off_out_world = kicad_rot_vec(pout.drill_offset_um, pout.world_rot_deg);
                    const double off_err = norm(off_out_world - off_exp_world);
                    if (off_err > options.geometry_tol_um + kZeroGap) {
                        drill_ok = false;
                        drill_msg = "Drill offset drifted by " + fmt_num(off_err, 2) +
                                    " um in board frame (limit " + fmt_num(options.geometry_tol_um, 2) + " um).";
                    }
                }
                if (!drill_ok) {
                    add_violation(kRefCodePadDrill, pad_obj, std::move(drill_msg));
                }

                // Copper layer mask check (accounting for legal side flip).
                const std::vector<std::string> expected_layers =
                    side_flipped ? flip_copper_layers(pin.copper_layers, in_b.copper_layers)
                                 : pin.copper_layers;
                if (pout.copper_layers != expected_layers) {
                    add_violation(kRefCodePadLayers, pad_obj,
                                  "Copper layer mask changed from [" + join_strings(expected_layers) +
                                      "] to [" + join_strings(pout.copper_layers) + "].");
                }
            }
        } else {
            report.component_fits.push_back({ref, side_flipped, expected_det, 0.0, 0});
        }

        // Invariant 3a: Courtyard preservation (F.CrtYd and B.CrtYd).
        auto check_courtyard_pair = [&](const PlacementCourtyard& cy_in,
                                        const PlacementCourtyard& cy_out,
                                        const char* side_label) {
            if (cy_in.empty()) return;
            if (cy_out.empty()) {
                add_violation(kRefCodeCourtyardDeleted, ref,
                              std::string("Courtyard ") + side_label + " of '" + ref + "' was deleted.");
                return;
            }
            double area_in = 0.0;
            double area_out = 0.0;
            double max_uncov = 0.0;
            if (!courtyard_preserved_under(cy_in, cy_out, best_fit, options.geometry_tol_um,
                                           area_in, area_out, max_uncov)) {
                double alt_a_in = 0.0;
                double alt_a_out = 0.0;
                double alt_uncov = 0.0;
                if (courtyard_preserved_under(cy_in, cy_out, alt_fit, options.geometry_tol_um,
                                              alt_a_in, alt_a_out, alt_uncov)) {
                    if (!component_mirrored) {
                        component_mirrored = true;
                        add_violation(kRefCodeFootprintMirrored, ref,
                                      std::string("Courtyard ") + side_label + " of '" + ref +
                                          "' matches a det=" + std::to_string(-expected_det) +
                                          " reflection instead of expected det=" + std::to_string(expected_det) + ".");
                    }
                } else {
                    add_violation(kRefCodeCourtyardShrunk, ref,
                                  std::string("Courtyard ") + side_label + " of '" + ref +
                                      "' shrunk or lost coverage: input area " + fmt_num(area_in * 1e-6, 4) +
                                      " mm^2, output area " + fmt_num(area_out * 1e-6, 4) +
                                      " mm^2, max uncovered boundary distance " + fmt_num(max_uncov, 2) + " um.");
                }
            }
        };

        if (!side_flipped) {
            check_courtyard_pair(in_comp.front_courtyard, out_comp.front_courtyard, "F.CrtYd");
            check_courtyard_pair(in_comp.back_courtyard, out_comp.back_courtyard, "B.CrtYd");
        } else {
            check_courtyard_pair(in_comp.front_courtyard, out_comp.back_courtyard, "F.CrtYd->B.CrtYd");
            check_courtyard_pair(in_comp.back_courtyard, out_comp.front_courtyard, "B.CrtYd->F.CrtYd");
        }
    }

    // -----------------------------------------------------------------------
    // Invariant 3b: Positive-area courtyard overlap absence on finished board
    // -----------------------------------------------------------------------
    if (options.check_courtyard_overlap) {
        std::vector<std::size_t> sorted_out;
        sorted_out.reserve(out_b.components.size());
        for (std::size_t i = 0; i < out_b.components.size(); ++i) sorted_out.push_back(i);
        std::sort(sorted_out.begin(), sorted_out.end(), [&](std::size_t a, std::size_t b) {
            return out_b.components[a].reference < out_b.components[b].reference;
        });

        for (std::size_t ii = 0; ii < sorted_out.size(); ++ii) {
            const auto& ca = out_b.components[sorted_out[ii]];
            for (std::size_t jj = ii + 1; jj < sorted_out.size(); ++jj) {
                const auto& cb = out_b.components[sorted_out[jj]];
                const auto check_side_overlap = [&](const PlacementCourtyard& ya,
                                                    const PlacementCourtyard& yb,
                                                    const char* layer_name) {
                    const double ov = compute_courtyard_overlap_area(ya, yb);
                    if (ov > 1.0) {  // > 1 um^2 positive-area overlap (touching == 0 is allowed)
                        add_violation(kRefCodeCourtyardOverlap, ca.reference + "/" + cb.reference,
                                      std::string("Positive-area ") + layer_name + " courtyard overlap of " +
                                          fmt_num(ov * 1e-6, 4) + " mm^2 between '" + ca.reference +
                                          "' and '" + cb.reference + "'.");
                    }
                };
                check_side_overlap(ca.front_courtyard, cb.front_courtyard, "F.CrtYd");
                check_side_overlap(ca.back_courtyard, cb.back_courtyard, "B.CrtYd");
            }
        }
    }

    // -----------------------------------------------------------------------
    // Invariant 5: Board outline and cutout geometry preservation
    // -----------------------------------------------------------------------
    {
        if (in_b.placement.warnings.empty() && !out_b.placement.warnings.empty()) {
            add_violation(kRefCodeOutlineChanged, "Edge.Cuts",
                          "Candidate board Edge.Cuts has unclosed segments: " +
                              join_strings(out_b.placement.warnings, "; "));
        }
        std::vector<Shape> in_outlines;
        std::vector<Shape> out_outlines;
        for (const auto& poly : in_b.placement.outlines) in_outlines.push_back(Shape::polygon(poly));
        for (const auto& poly : out_b.placement.outlines) out_outlines.push_back(Shape::polygon(poly));

        double sym_diff = 0.0;
        double max_dist = 0.0;
        if (!regions_match_within(in_outlines, out_outlines, options.geometry_tol_um, sym_diff, max_dist)) {
            add_violation(kRefCodeOutlineChanged, "Edge.Cuts",
                          "Board outline geometry changed: symmetric difference " +
                              fmt_num(sym_diff * 1e-6, 4) + " mm^2, max boundary deviation " +
                              (std::isfinite(max_dist) ? fmt_num(max_dist, 2) + " um." : "unmatched loop."));
        }

        double cut_diff = 0.0;
        double cut_dist = 0.0;
        if (!regions_match_within(in_b.placement.cutouts, out_b.placement.cutouts,
                                  options.geometry_tol_um, cut_diff, cut_dist)) {
            add_violation(kRefCodeCutoutChanged, "Edge.Cuts",
                          "Board cutout geometry changed: symmetric difference " +
                              fmt_num(cut_diff * 1e-6, 4) + " mm^2, max boundary deviation " +
                              (std::isfinite(cut_dist) ? fmt_num(cut_dist, 2) + " um." : "unmatched cutout."));
        }
    }

    // -----------------------------------------------------------------------
    // Invariant 6: Netlist pad partition preservation + authorized ECO swaps
    // -----------------------------------------------------------------------
    if (options.eco) {
        const auto& eco = *options.eco;

        // Apply Item 125 equal-part swaps first.
        for (const auto& ps : eco.part_swaps) {
            auto ita = ref_pad_slots.find(ps.ref_a);
            auto itb = ref_pad_slots.find(ps.ref_b);
            if (ita == ref_pad_slots.end() || itb == ref_pad_slots.end()) {
                add_violation(kRefCodeEcoInvalid, ps.ref_a + "/" + ps.ref_b,
                              "ECO part swap names a missing component ('" + ps.ref_a + "' or '" +
                                  ps.ref_b + "').");
                continue;
            }
            bool compatible = (ita->second.size() == itb->second.size());
            if (compatible) {
                for (const auto& [pnum, slots_a] : ita->second) {
                    const auto sb = itb->second.find(pnum);
                    if (sb == itb->second.end() || sb->second.size() != slots_a.size()) {
                        compatible = false;
                        break;
                    }
                }
            }
            if (!compatible) {
                add_violation(kRefCodeEcoInvalid, ps.ref_a + "/" + ps.ref_b,
                              "ECO part swap components '" + ps.ref_a + "' and '" + ps.ref_b +
                                  "' do not have matching copper pad sets.");
                continue;
            }
            if (ps.swap_nets) {
                for (const auto& [pnum, slots_a] : ita->second) {
                    const auto& slots_b = itb->second.at(pnum);
                    for (std::size_t k = 0; k < slots_a.size(); ++k) {
                        const PadKey ka{ps.ref_a, pnum, slots_a[k]};
                        const PadKey kb{ps.ref_b, pnum, slots_b[k]};
                        std::swap(expected_nets[ka], expected_nets[kb]);
                    }
                }
            }
            ++report.eco_swaps_applied;
        }

        // Validate and apply Item 70 pin assignments as a net-conserving permutation.
        if (!eco.pin_assignments.empty()) {
            std::map<PadKey, EcoPinAssignment> resolved;
            std::vector<std::string> old_multiset;
            std::vector<std::string> new_multiset;
            bool eco_pins_valid = true;

            for (const auto& fa : eco.pin_assignments) {
                auto rit = ref_pad_slots.find(fa.ref);
                if (rit == ref_pad_slots.end() || !rit->second.contains(fa.pad)) {
                    eco_pins_valid = false;
                    add_violation(kRefCodeEcoInvalid, fa.ref + "." + fa.pad,
                                  "ECO pin assignment targets unknown copper pad '" + fa.ref + "." + fa.pad + "'.");
                    continue;
                }
                const auto& slots = rit->second.at(fa.pad);
                if (slots.size() != 1) {
                    eco_pins_valid = false;
                    add_violation(kRefCodeEcoInvalid, fa.ref + "." + fa.pad,
                                  "ECO pin assignment targets ambiguous duplicate pad '" + fa.ref + "." + fa.pad + "'.");
                    continue;
                }
                const PadKey pk{fa.ref, fa.pad, slots[0]};
                if (resolved.contains(pk)) {
                    eco_pins_valid = false;
                    add_violation(kRefCodeEcoInvalid, fa.ref + "." + fa.pad,
                                  "ECO lists pad '" + fa.ref + "." + fa.pad + "' more than once.");
                    continue;
                }
                const std::string& cur_net = expected_nets.at(pk);
                if (cur_net != fa.old_net) {
                    eco_pins_valid = false;
                    add_violation(kRefCodeEcoInvalid, fa.ref + "." + fa.pad,
                                  "ECO old_net '" + fa.old_net + "' does not match input net '" + cur_net + "'.");
                    continue;
                }
                resolved[pk] = fa;
                old_multiset.push_back(fa.old_net);
                new_multiset.push_back(fa.new_net);
            }

            std::sort(old_multiset.begin(), old_multiset.end());
            std::sort(new_multiset.begin(), new_multiset.end());
            if (eco_pins_valid && old_multiset != new_multiset) {
                eco_pins_valid = false;
                add_violation(kRefCodeEcoInvalid, "eco",
                              "ECO pin assignments do not form a net-preserving swap permutation.");
            }

            if (eco_pins_valid) {
                for (const auto& [pk, fa] : resolved) {
                    expected_nets[pk] = fa.new_net;
                    if (fa.old_net != fa.new_net) ++report.eco_swaps_applied;
                }
            }
        }
    }

    // Compare expected vs actual netlist pad partitions across all matched copper pads.
    {
        auto pad_label = [](const PadKey& pk) -> std::string {
            if (pk.slot == 0) return pk.ref + "." + pk.pad;
            return pk.ref + "." + pk.pad + "#" + std::to_string(pk.slot);
        };

        std::map<std::string, std::vector<PadKey>> exp_by_net;
        std::map<std::string, std::vector<PadKey>> act_by_net;
        std::vector<PadKey> exp_unconnected;
        std::vector<PadKey> act_unconnected;

        for (const auto& [pk, net] : expected_nets) {
            if (net.empty()) exp_unconnected.push_back(pk);
            else exp_by_net[net].push_back(pk);
        }
        for (const auto& [pk, net] : actual_nets) {
            if (net.empty()) act_unconnected.push_back(pk);
            else act_by_net[net].push_back(pk);
        }

        // Check unconnected pad set identity.
        const std::set<PadKey> exp_nc(exp_unconnected.begin(), exp_unconnected.end());
        const std::set<PadKey> act_nc(act_unconnected.begin(), act_unconnected.end());
        for (const auto& pk : exp_nc) {
            if (!act_nc.contains(pk)) {
                add_violation(kRefCodeNetPartitionChanged, pad_label(pk),
                              "Unconnected pad '" + pad_label(pk) + "' was attached to net '" +
                                  actual_nets.at(pk) + "'.");
            }
        }
        for (const auto& pk : act_nc) {
            if (!exp_nc.contains(pk)) {
                add_violation(kRefCodeNetPartitionChanged, pad_label(pk),
                              "Connected pad '" + pad_label(pk) + "' (expected net '" +
                                  expected_nets.at(pk) + "') became unconnected.");
            }
        }

        // Compare exact equivalence classes of connected pads.
        std::map<std::vector<PadKey>, std::string> exp_classes;
        std::map<std::vector<PadKey>, std::string> act_classes;
        for (auto& [net, pads] : exp_by_net) {
            std::sort(pads.begin(), pads.end());
            exp_classes[pads] = net;
        }
        for (auto& [net, pads] : act_by_net) {
            std::sort(pads.begin(), pads.end());
            act_classes[pads] = net;
        }

        auto format_pad_list = [&](const std::vector<PadKey>& pads) -> std::string {
            std::vector<std::string> labels;
            labels.reserve(pads.size());
            for (const auto& pk : pads) labels.push_back(pad_label(pk));
            return "[" + join_strings(labels, ", ") + "]";
        };

        for (const auto& [pads, net] : exp_classes) {
            if (!act_classes.contains(pads)) {
                add_violation(kRefCodeNetPartitionChanged, net,
                              "Expected net '" + net + "' pad group " + format_pad_list(pads) +
                                  " is not preserved on the candidate board.");
            }
        }
        for (const auto& [pads, net] : act_classes) {
            if (!exp_classes.contains(pads)) {
                add_violation(kRefCodeNetPartitionChanged, net,
                              "Candidate net '" + net + "' pad group " + format_pad_list(pads) +
                                  " does not match any expected input net.");
            }
        }
    }

    // 7. Multilayer zone-family semantic signature comparison (plan item 198).
    if (options.check_zones) {
        const ZoneComparisonReport zcmp =
            compare_pcb_zones(reference_input, candidate_output, options.zone_options);
        report.zones_checked = zcmp.zones_checked;
        report.zone_drifts = zcmp.drifts;
        for (const auto& zd : zcmp.drifts) {
            add_violation(kRefCodeZoneSemanticDrift, zd.zone_label, zd.detail);
        }
    }

    return report;
}

InputRefereeReport verify_board_text_against_input_text(std::string_view reference_pcb_text,
                                                        std::string_view candidate_pcb_text,
                                                        const InputRefereeOptions& options) {
    const KiCadPcb ref_pcb = read_kicad_pcb(reference_pcb_text);
    const KiCadPcb cand_pcb = read_kicad_pcb(candidate_pcb_text);
    return verify_board_against_input(ref_pcb, cand_pcb, options);
}

InputRefereeReport verify_board_files_against_input(const std::string& reference_pcb_path,
                                                    const std::string& candidate_pcb_path,
                                                    const InputRefereeOptions& options) {
    const std::string ref_text = read_file(reference_pcb_path);
    const std::string cand_text = read_file(candidate_pcb_path);
    return verify_board_text_against_input_text(ref_text, cand_text, options);
}

}  // namespace kr
