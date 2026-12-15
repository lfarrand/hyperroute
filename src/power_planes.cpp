// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/power_planes.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>

#include "kr/current_sizing.hpp"
#include "kr/router.hpp"

namespace kr {

namespace {

std::string trim_ws(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

bool ends_with_sv(std::string_view s, std::string_view suf) {
    return s.size() >= suf.size() && s.substr(s.size() - suf.size()) == suf;
}

bool starts_with_sv(std::string_view s, std::string_view pre) {
    return s.size() >= pre.size() && s.substr(0, pre.size()) == pre;
}

bool has_signal_suffix(std::string_view up) {
    static constexpr std::string_view kSuf[] = {
        "_EN",     "_ENABLE", "_PG",    "_PGOOD", "_OK",    "_FB",    "_DET",   "_SENSE",
        "_SNS",    "_FAULT",  "_FLT",   "_SW",    "_CTL",   "_CTRL",  "_MON",   "_GOOD",
        "_RST",    "_RESET",  "_INT",   "_SDA",   "_SCL",   "_TX",    "_RX",    "_CLK",
        "_CS",     "_PWM",    "_ALERT", "_FLAG",  "_STAT",  "_SHDN",  "_DIS",   "_SEL",
        "_DIV",    "_N",      "_P",
    };
    for (std::string_view suf : kSuf) {
        if (up.size() > suf.size() && ends_with_sv(up, suf)) return true;
    }
    return false;
}

bool is_voltage_rail_token(std::string_view tok) {
    if (tok.empty()) return false;
    std::size_t i = 0;
    if (tok[0] == '+' || tok[0] == '-') {
        ++i;
        if (i >= tok.size()) return false;
        // +VCC, +VDD, +BATT, +VIN, +VBUS, etc.
        if (tok[i] == 'V' || starts_with_sv(tok.substr(i), "BAT") || starts_with_sv(tok.substr(i), "PWR")) {
            return true;
        }
        // +3V3, +5V, +12V, +3.3V, -5V, +1V8...
        if (std::isdigit(static_cast<unsigned char>(tok[i]))) return true;
        return false;
    }
    // Bare voltage rails: 3V3, 3.3V, 5V, 12V, 24V, 1V8, 1.8V, 5V_USB, 3V3_DIG, 3V3A
    if (std::isdigit(static_cast<unsigned char>(tok[0]))) {
        std::size_t p = 0;
        while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
        if (p < tok.size() && tok[p] == '.') {
            ++p;
            std::size_t d0 = p;
            while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
            if (p == d0) return false;
        }
        if (p < tok.size() && tok[p] == 'V') {
            ++p;
            while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
            if (p == tok.size() || tok[p] == '_' || tok[p] == '-' || tok[p] == 'A' || tok[p] == 'D' ||
                tok[p] == 'P' || tok[p] == 'S') {
                return true;
            }
        }
        return false;
    }
    // V3V3, V3P3, V5P0, V1P8, V12, V5, V33
    if (tok.size() >= 2 && tok[0] == 'V' && std::isdigit(static_cast<unsigned char>(tok[1]))) {
        std::size_t p = 1;
        while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
        if (p == tok.size() || tok[p] == 'V' || tok[p] == 'P' || tok[p] == '_' || tok[p] == '-' ||
            tok[p] == 'A' || tok[p] == 'D') {
            return true;
        }
    }
    return false;
}

bool is_named_power_token(std::string_view tok) {
    static constexpr std::string_view kExactOrPrefix[] = {
        "VCC",   "VDD",   "VBUS",  "VBAT",  "VBATT", "VIN",   "VSYS",  "VOUT",
        "VREF",  "AVCC",  "DVCC",  "AVDD",  "DVDD",  "VDDIO", "VCORE", "VCCA",
        "VCCD",  "VDDA",  "VDDD",  "VPP",   "VEE",   "VLED",  "VPWR",  "PWR",
        "POWER", "VREG",  "VSUP",  "BATT",
    };
    for (std::string_view pre : kExactOrPrefix) {
        if (tok == pre) return true;
        if (tok.size() > pre.size() && starts_with_sv(tok, pre)) {
            char next = tok[pre.size()];
            if (next == '_' || next == '-' || std::isdigit(static_cast<unsigned char>(next)) ||
                next == 'A' || next == 'D' || next == 'P' || next == 'I' || next == 'O' ||
                next == 'C' || next == 'M') {
                return true;
            }
        }
    }
    return false;
}

double polygon_signed_area_um2(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double a = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& p = poly[i];
        const Vec2& q = poly[(i + 1) % poly.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return 0.5 * a;
}

bool is_axis_aligned_rect(const std::vector<Vec2>& poly, Box& out) {
    if (poly.size() != 4) return false;
    out = Box{};
    for (const Vec2& p : poly) out.add(p);
    if (out.x1 - out.x0 < 1e-3 || out.y1 - out.y0 < 1e-3) return false;
    for (std::size_t i = 0; i < 4; ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % 4];
        const bool horiz = std::abs(a.y - b.y) < 1e-3;
        const bool vert = std::abs(a.x - b.x) < 1e-3;
        if (!horiz && !vert) return false;
    }
    return true;
}

// Compute the rectilinear grid dimensions over `bb` capped to at most `max_cells` cells.
struct PlaneGrid {
    double x0 = 0.0, y0 = 0.0;
    double cell_um = 500.0;
    int nx = 0, ny = 0;

    Vec2 cell_center(int gx, int gy) const {
        return {x0 + (gx + 0.5) * cell_um, y0 + (gy + 0.5) * cell_um};
    }
    Vec2 vertex_pos(int vx, int vy) const {
        return {x0 + vx * cell_um, y0 + vy * cell_um};
    }
    std::size_t cidx(int gx, int gy) const {
        return static_cast<std::size_t>(gy) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(gx);
    }
};

PlaneGrid make_plane_grid(const Box& bb, double target_cell_um, int max_cells) {
    PlaneGrid pg;
    const double w = std::max(1.0, bb.x1 - bb.x0);
    const double h = std::max(1.0, bb.y1 - bb.y0);
    double c = std::clamp(target_cell_um, 150.0, 1000.0);
    while ((std::ceil(w / c) + 2.0) * (std::ceil(h / c) + 2.0) > static_cast<double>(max_cells)) {
        c *= 1.15;
    }
    pg.cell_um = c;
    pg.nx = std::max(1, static_cast<int>(std::ceil(w / c)));
    pg.ny = std::max(1, static_cast<int>(std::ceil(h / c)));
    // Center grid symmetrically on bb so inset edges align cleanly.
    pg.x0 = 0.5 * (bb.x0 + bb.x1) - 0.5 * pg.nx * c;
    pg.y0 = 0.5 * (bb.y0 + bb.y1) - 0.5 * pg.ny * c;
    return pg;
}

bool cell_inside_inset_board(const Board& board, const PlaneGrid& pg, int gx, int gy, double edge_inset) {
    const double cx0 = pg.x0 + gx * pg.cell_um;
    const double cy0 = pg.y0 + gy * pg.cell_um;
    const double cx1 = cx0 + pg.cell_um;
    const double cy1 = cy0 + pg.cell_um;
    const std::array<Vec2, 5> pts = {{
        {0.5 * (cx0 + cx1), 0.5 * (cy0 + cy1)},
        {cx0, cy0},
        {cx1, cy0},
        {cx1, cy1},
        {cx0, cy1},
    }};
    for (const Vec2& p : pts) {
        if (!board.boundaries.empty()) {
            if (!board.inside_outline(p)) return false;
            if (board.dist_to_outline(p) < edge_inset) return false;
        }
        for (const Shape& cut : board.cutouts) {
            if (point_in_shape(p, cut) || dist_point_shape(p, cut) < edge_inset) return false;
        }
    }
    return true;
}

// Fill enclosed holes in a binary mask (cells unreachable from the exterior border),
// optionally refusing to fill cells forbidden by `forbid_fill`.
void fill_mask_holes(std::vector<uint8_t>& mask, int nx, int ny, const std::vector<uint8_t>* forbid_fill = nullptr) {
    const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    std::vector<uint8_t> outside(n, 0);
    std::queue<int> q;
    auto push = [&](int x, int y) {
        const std::size_t i = static_cast<std::size_t>(y) * nx + x;
        if (mask[i] || outside[i]) return;
        outside[i] = 1;
        q.push(static_cast<int>(i));
    };
    for (int x = 0; x < nx; ++x) {
        push(x, 0);
        push(x, ny - 1);
    }
    for (int y = 0; y < ny; ++y) {
        push(0, y);
        push(nx - 1, y);
    }
    static constexpr int kDx4[4] = {1, -1, 0, 0};
    static constexpr int kDy4[4] = {0, 0, 1, -1};
    while (!q.empty()) {
        const int cur = q.front();
        q.pop();
        const int x = cur % nx, y = cur / nx;
        for (int d = 0; d < 4; ++d) {
            const int xx = x + kDx4[d], yy = y + kDy4[d];
            if (xx >= 0 && xx < nx && yy >= 0 && yy < ny) push(xx, yy);
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!mask[i] && !outside[i]) {
            if (!forbid_fill || !(*forbid_fill)[i]) mask[i] = 1;
        }
    }
}

// Eliminate 2x2 diagonal checkerboard pinches so the boundary has no degree-4 vertices
// (guaranteeing a single clean simple polygon with no self-touching corners).
void remove_diagonal_pinches(std::vector<uint8_t>& mask, int nx, int ny) {
    bool changed = true;
    int guard = 0;
    while (changed && guard++ < 16) {
        changed = false;
        for (int y = 0; y + 1 < ny; ++y) {
            for (int x = 0; x + 1 < nx; ++x) {
                const std::size_t i00 = static_cast<std::size_t>(y) * nx + x;
                const std::size_t i10 = i00 + 1;
                const std::size_t i01 = i00 + nx;
                const std::size_t i11 = i01 + 1;
                const uint8_t a = mask[i00], b = mask[i10], c = mask[i01], d = mask[i11];
                if (a && !b && !c && d) {
                    mask[i11] = 0;
                    changed = true;
                } else if (!a && b && c && !d) {
                    mask[i01] = 0;
                    changed = true;
                }
            }
        }
    }
}

// Keep the single best 4-connected component of `mask`: the one covering the most `preferred_pts`,
// breaking ties by largest cell count, then lexicographically smallest seed cell.
void keep_best_component(std::vector<uint8_t>& mask, const PlaneGrid& pg, const std::vector<Vec2>& preferred_pts) {
    const int nx = pg.nx, ny = pg.ny;
    const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    std::vector<int> comp(n, -1);
    struct CompInfo {
        int id = -1;
        int pref_hits = 0;
        int cells = 0;
        std::size_t first_cell = 0;
    };
    std::vector<CompInfo> comps;
    static constexpr int kDx4[4] = {1, -1, 0, 0};
    static constexpr int kDy4[4] = {0, 0, 1, -1};
    std::queue<int> q;
    for (std::size_t i = 0; i < n; ++i) {
        if (!mask[i] || comp[i] >= 0) continue;
        const int id = static_cast<int>(comps.size());
        CompInfo info;
        info.id = id;
        info.first_cell = i;
        comp[i] = id;
        q.push(static_cast<int>(i));
        while (!q.empty()) {
            const int cur = q.front();
            q.pop();
            ++info.cells;
            const int x = cur % nx, y = cur / nx;
            for (int d = 0; d < 4; ++d) {
                const int xx = x + kDx4[d], yy = y + kDy4[d];
                if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                const std::size_t ni = static_cast<std::size_t>(yy) * nx + xx;
                if (mask[ni] && comp[ni] < 0) {
                    comp[ni] = id;
                    q.push(static_cast<int>(ni));
                }
            }
        }
        comps.push_back(info);
    }
    if (comps.size() <= 1) return;
    for (const Vec2& p : preferred_pts) {
        const int gx = static_cast<int>(std::floor((p.x - pg.x0) / pg.cell_um));
        const int gy = static_cast<int>(std::floor((p.y - pg.y0) / pg.cell_um));
        if (gx >= 0 && gx < nx && gy >= 0 && gy < ny) {
            const int cid = comp[pg.cidx(gx, gy)];
            if (cid >= 0) ++comps[static_cast<std::size_t>(cid)].pref_hits;
        }
    }
    const auto best = std::min_element(comps.begin(), comps.end(), [](const CompInfo& a, const CompInfo& b) {
        if (a.pref_hits != b.pref_hits) return a.pref_hits > b.pref_hits;
        if (a.cells != b.cells) return a.cells > b.cells;
        return a.first_cell < b.first_cell;
    });
    const int keep_id = best->id;
    for (std::size_t i = 0; i < n; ++i) {
        if (comp[i] != keep_id) mask[i] = 0;
    }
}

// Extract the outer CCW rectilinear polygon boundary of a single hole-free, pinch-free 4-connected mask.
// Collinear consecutive edges are merged so rectangular regions yield exactly 4 vertices.
std::vector<Vec2> extract_rectilinear_polygon(const std::vector<uint8_t>& mask, const PlaneGrid& pg) {
    const int nx = pg.nx, ny = pg.ny;
    auto at = [&](int x, int y) -> bool {
        if (x < 0 || x >= nx || y < 0 || y >= ny) return false;
        return mask[static_cast<std::size_t>(y) * nx + x] != 0;
    };

    // Directed boundary edges on the dual vertex grid [0..nx] x [0..ny], oriented CCW around filled cells.
    // Vertex key = vy * (nx + 1) + vx.
    const int vstride = nx + 1;
    auto vkey = [vstride](int vx, int vy) -> int { return vy * vstride + vx; };
    std::map<int, std::vector<int>> adj;
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            if (!at(x, y)) continue;
            // Bottom edge (y - 1 outside): (x, y) -> (x + 1, y)
            if (!at(x, y - 1)) adj[vkey(x, y)].push_back(vkey(x + 1, y));
            // Right edge (x + 1 outside): (x + 1, y) -> (x + 1, y + 1)
            if (!at(x + 1, y)) adj[vkey(x + 1, y)].push_back(vkey(x + 1, y + 1));
            // Top edge (y + 1 outside): (x + 1, y + 1) -> (x, y + 1)
            if (!at(x, y + 1)) adj[vkey(x + 1, y + 1)].push_back(vkey(x, y + 1));
            // Left edge (x - 1 outside): (x, y + 1) -> (x, y)
            if (!at(x - 1, y)) adj[vkey(x, y + 1)].push_back(vkey(x, y));
        }
    }
    if (adj.empty()) return {};

    // Walk all closed boundary loops and pick the one with the largest positive signed area (the outer loop).
    std::set<std::pair<int, int>> used;
    std::vector<Vec2> best_poly;
    double best_area = 0.0;

    for (const auto& [start_v, nbrs] : adj) {
        for (int first_next : nbrs) {
            if (used.count({start_v, first_next})) continue;
            std::vector<std::pair<int, int>> loop_v;
            int prev = start_v;
            int cur = first_next;
            used.insert({prev, cur});
            loop_v.push_back({prev % vstride, prev / vstride});
            int safety = 0;
            const int max_steps = 4 * nx * ny + 16;
            while (cur != start_v && safety++ < max_steps) {
                loop_v.push_back({cur % vstride, cur / vstride});
                auto it = adj.find(cur);
                if (it == adj.end() || it->second.empty()) break;
                int chosen = -1;
                const int dx_in = (cur % vstride) - (prev % vstride);
                const int dy_in = (cur / vstride) - (prev / vstride);
                // If degree > 1 (shouldn't happen after pinch removal, but safe fallback), prefer rightmost turn.
                int best_turn = 100;
                for (int cand : it->second) {
                    if (used.count({cur, cand})) continue;
                    const int dx_out = (cand % vstride) - (cur % vstride);
                    const int dy_out = (cand / vstride) - (cur / vstride);
                    const int cr = dx_in * dy_out - dy_in * dx_out;
                    const int dt = dx_in * dx_out + dy_in * dy_out;
                    int score = (cr < 0) ? 0 : (dt > 0 ? 1 : (cr > 0 ? 2 : 3));
                    if (score < best_turn) {
                        best_turn = score;
                        chosen = cand;
                    }
                }
                if (chosen < 0) break;
                used.insert({cur, chosen});
                prev = cur;
                cur = chosen;
            }
            if (cur != start_v || loop_v.size() < 4) continue;

            // Simplify collinear consecutive vertices.
            std::vector<Vec2> simplified;
            const std::size_t m = loop_v.size();
            for (std::size_t i = 0; i < m; ++i) {
                const auto& a = loop_v[(i + m - 1) % m];
                const auto& b = loop_v[i];
                const auto& c = loop_v[(i + 1) % m];
                const int dx1 = b.first - a.first, dy1 = b.second - a.second;
                const int dx2 = c.first - b.first, dy2 = c.second - b.second;
                if (dx1 * dy2 - dy1 * dx2 == 0) continue;  // collinear
                simplified.push_back(pg.vertex_pos(b.first, b.second));
            }
            const double area = polygon_signed_area_um2(simplified);
            if (area > best_area && simplified.size() >= 3) {
                best_area = area;
                best_poly = std::move(simplified);
            }
        }
    }
    return best_poly;
}

std::vector<Vec2> build_whole_board_outline(const Board& board, double edge_inset) {
    Box bb = board.outline_bbox();
    if (bb.empty()) {
        for (const Pad& pad : board.pads) bb.add(pad.pos);
        if (bb.empty()) return {};
        bb = bb.inflated(1000.0);
        const double x0 = bb.x0 + edge_inset, y0 = bb.y0 + edge_inset;
        const double x1 = bb.x1 - edge_inset, y1 = bb.y1 - edge_inset;
        if (x1 - x0 < 500.0 || y1 - y0 < 500.0) return {};
        return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    }

    // Fast exact 4-vertex path for rectangular board outlines with no cutouts.
    Box rect;
    if (board.boundaries.size() == 1 && board.cutouts.empty() &&
        is_axis_aligned_rect(board.boundaries[0], rect)) {
        const double x0 = rect.x0 + edge_inset, y0 = rect.y0 + edge_inset;
        const double x1 = rect.x1 - edge_inset, y1 = rect.y1 - edge_inset;
        if (x1 - x0 < 500.0 || y1 - y0 < 500.0) return {};
        return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    }

    // General / non-rectangular board outline: sample interior grid and extract clean rectilinear polygon.
    const double max_dim = std::max(bb.x1 - bb.x0, bb.y1 - bb.y0);
    const PlaneGrid pg = make_plane_grid(bb, max_dim / 140.0, 22000);
    const std::size_t n = static_cast<std::size_t>(pg.nx) * static_cast<std::size_t>(pg.ny);
    std::vector<uint8_t> mask(n, 0);
    for (int y = 0; y < pg.ny; ++y) {
        for (int x = 0; x < pg.nx; ++x) {
            if (cell_inside_inset_board(board, pg, x, y, edge_inset)) {
                mask[pg.cidx(x, y)] = 1;
            }
        }
    }
    fill_mask_holes(mask, pg.nx, pg.ny);
    remove_diagonal_pinches(mask, pg.nx, pg.ny);
    keep_best_component(mask, pg, {});
    return extract_rectilinear_polygon(mask, pg);
}

std::vector<Vec2> on_board_pad_positions(const Board& board, int net_idx) {
    std::vector<Vec2> pts;
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return pts;
    for (int pi : board.nets[static_cast<std::size_t>(net_idx)].pads) {
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        if (board.pad_place(pad) == PadPlace::OnBoard) pts.push_back(pad.pos);
    }
    return pts;
}

// Build a local pour around `pad_pts`, clipped to the inset board outline and kept at least
// `sep_gap_um` away from `sibling_polys` on the same layer.
std::vector<Vec2> build_local_pour_outline(const Board& board, const std::vector<Vec2>& pad_pts,
                                           double edge_inset, double pad_margin_um,
                                           const std::vector<Shape>& sibling_polys, double sep_gap_um) {
    if (pad_pts.empty()) return {};
    Box board_bb = board.outline_bbox();
    Box pbb;
    for (const Vec2& p : pad_pts) pbb.add(p);
    Box local_bb = pbb.inflated(pad_margin_um);
    if (!board_bb.empty()) {
        local_bb.x0 = std::max(local_bb.x0, board_bb.x0 + edge_inset);
        local_bb.y0 = std::max(local_bb.y0, board_bb.y0 + edge_inset);
        local_bb.x1 = std::min(local_bb.x1, board_bb.x1 - edge_inset);
        local_bb.y1 = std::min(local_bb.y1, board_bb.y1 - edge_inset);
    }
    if (local_bb.x1 - local_bb.x0 < 400.0 || local_bb.y1 - local_bb.y0 < 400.0) return {};

    // Fast exact rectangle when board is rectangular, no cutouts, and no sibling zones on this layer.
    Box rect;
    if (sibling_polys.empty() && board.cutouts.empty() &&
        (board.boundaries.empty() || (board.boundaries.size() == 1 && is_axis_aligned_rect(board.boundaries[0], rect)))) {
        return {{local_bb.x0, local_bb.y0}, {local_bb.x1, local_bb.y0},
                {local_bb.x1, local_bb.y1}, {local_bb.x0, local_bb.y1}};
    }

    const double max_dim = std::max(local_bb.x1 - local_bb.x0, local_bb.y1 - local_bb.y0);
    const PlaneGrid pg = make_plane_grid(local_bb, max_dim / 80.0, 12000);
    const std::size_t n = static_cast<std::size_t>(pg.nx) * static_cast<std::size_t>(pg.ny);
    const double cell_half_diag = pg.cell_um * 0.7071067811865476;
    std::vector<uint8_t> mask(n, 0);
    std::vector<uint8_t> forbid(n, 0);
    for (int y = 0; y < pg.ny; ++y) {
        for (int x = 0; x < pg.nx; ++x) {
            const std::size_t ci = pg.cidx(x, y);
            if (!cell_inside_inset_board(board, pg, x, y, edge_inset)) {
                forbid[ci] = 1;
                continue;
            }
            const Vec2 c = pg.cell_center(x, y);
            bool near_sibling = false;
            for (const Shape& sp : sibling_polys) {
                if (point_in_shape(c, sp) || dist_point_shape(c, sp) < sep_gap_um + cell_half_diag) {
                    near_sibling = true;
                    break;
                }
            }
            if (near_sibling) {
                forbid[ci] = 1;
                continue;
            }
            mask[ci] = 1;
        }
    }
    fill_mask_holes(mask, pg.nx, pg.ny, &forbid);
    remove_diagonal_pinches(mask, pg.nx, pg.ny);
    keep_best_component(mask, pg, pad_pts);
    return extract_rectilinear_polygon(mask, pg);
}

// Build K >= 2 non-overlapping, clearance-separated rectilinear Voronoi split-plane polygons on one layer.
// Returns one polygon per rail in `rail_nets` (empty vector if a rail was eroded away).
std::vector<std::vector<Vec2>> build_split_plane_outlines(const Board& board,
                                                          const std::vector<int>& rail_nets,
                                                          double edge_inset,
                                                          double split_gap_um) {
    const std::size_t k_rails = rail_nets.size();
    std::vector<std::vector<Vec2>> result(k_rails);
    if (k_rails < 2) return result;

    Box bb = board.outline_bbox();
    if (bb.empty()) {
        for (const Pad& pad : board.pads) bb.add(pad.pos);
        if (bb.empty()) return result;
        bb = bb.inflated(1000.0);
    }

    std::vector<std::vector<Vec2>> rail_pads(k_rails);
    for (std::size_t r = 0; r < k_rails; ++r) {
        rail_pads[r] = on_board_pad_positions(board, rail_nets[r]);
    }

    const double max_dim = std::max(bb.x1 - bb.x0, bb.y1 - bb.y0);
    const PlaneGrid pg = make_plane_grid(bb, max_dim / 120.0, 20000);
    const int nx = pg.nx, ny = pg.ny;
    const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);

    std::vector<int16_t> orig_owner(n, -1);
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            if (!cell_inside_inset_board(board, pg, x, y, edge_inset)) continue;
            const Vec2 c = pg.cell_center(x, y);
            int best_r = -1;
            double best_d2 = std::numeric_limits<double>::infinity();
            for (std::size_t r = 0; r < k_rails; ++r) {
                for (const Vec2& p : rail_pads[r]) {
                    const double dx = c.x - p.x;
                    const double dy = c.y - p.y;
                    const double d2 = dx * dx + dy * dy;
                    // Strict `<` with deterministic epsilon ensures canonical tie-breaking by rail index.
                    if (d2 < best_d2 - 1e-6) {
                        best_d2 = d2;
                        best_r = static_cast<int>(r);
                    }
                }
            }
            orig_owner[pg.cidx(x, y)] = static_cast<int16_t>(best_r);
        }
    }

    // Erode each region away from every cell belonging to a different rail so that the resulting
    // cell squares are strictly separated by >= split_gap_um everywhere.
    const double erode_r = 0.5 * split_gap_um + pg.cell_um * 1.5;
    const double erode_r2 = erode_r * erode_r;
    const int r_cells = std::max(1, static_cast<int>(std::ceil(erode_r / pg.cell_um)));
    std::vector<int16_t> kept_owner = orig_owner;

    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            const std::size_t ci = pg.cidx(x, y);
            const int16_t own = orig_owner[ci];
            if (own < 0) continue;
            bool too_close = false;
            const int y0 = std::max(0, y - r_cells), y1 = std::min(ny - 1, y + r_cells);
            const int x0 = std::max(0, x - r_cells), x1 = std::min(nx - 1, x + r_cells);
            for (int yy = y0; yy <= y1 && !too_close; ++yy) {
                const double dy = static_cast<double>(yy - y) * pg.cell_um;
                for (int xx = x0; xx <= x1; ++xx) {
                    const int16_t o2 = orig_owner[pg.cidx(xx, yy)];
                    if (o2 < 0 || o2 == own) continue;
                    const double dx = static_cast<double>(xx - x) * pg.cell_um;
                    if (dx * dx + dy * dy <= erode_r2) {
                        too_close = true;
                        break;
                    }
                }
            }
            if (too_close) kept_owner[ci] = -1;
        }
    }

    for (std::size_t r = 0; r < k_rails; ++r) {
        std::vector<uint8_t> mask(n, 0);
        std::vector<uint8_t> forbid(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            if (kept_owner[i] == static_cast<int16_t>(r)) {
                mask[i] = 1;
            } else if (orig_owner[i] != static_cast<int16_t>(r)) {
                forbid[i] = 1;
            }
        }
        fill_mask_holes(mask, nx, ny, &forbid);
        remove_diagonal_pinches(mask, nx, ny);
        keep_best_component(mask, pg, rail_pads[r]);
        result[r] = extract_rectilinear_polygon(mask, pg);
    }
    return result;
}

double net_raw_clearance(const Board& board, int net_idx, const RouterOptions& opt) {
    const double c = (net_idx >= 0 && static_cast<std::size_t>(net_idx) < board.nets.size() &&
                      board.nets[static_cast<std::size_t>(net_idx)].clearance > 0.0)
                         ? board.nets[static_cast<std::size_t>(net_idx)].clearance
                         : board.default_clearance;
    return std::max({c, opt.min_clearance_um, 150.0});
}

void lookup_copper_thickness(const KiCadStackup& stackup, const std::string& layer_name, bool is_outer,
                             double& out_um, std::string& out_source) {
    const LayerCopperThickness lt = resolve_layer_copper_thickness_um(stackup, layer_name, is_outer);
    if (lt.valid) {
        out_um = lt.finished_thickness_um;
        out_source = (lt.source == ThicknessSource::Stackup) ? "stackup" : "default";
        return;
    }
    out_um = is_outer ? kDefaultOuterThicknessUm : kDefaultInnerThicknessUm;
    out_source = "default";
}

bool is_solid_connect_net(const RouterOptions& opt, const std::string& net_name) {
    return std::find(opt.plane_solid_nets.begin(), opt.plane_solid_nets.end(), net_name) !=
           opt.plane_solid_nets.end();
}

}  // namespace

const char* plane_topology_name(PlaneTopology topo) {
    switch (topo) {
        case PlaneTopology::Whole: return "whole";
        case PlaneTopology::Split: return "split";
        case PlaneTopology::Local: return "local";
    }
    return "whole";
}

bool parse_plane_spec(std::string_view spec, PlaneSpec& out, std::string& error) {
    const std::string trimmed = trim_ws(spec);
    if (trimmed.empty()) {
        error = "empty plane specification (expected NET:LAYER)";
        return false;
    }
    const std::size_t colon = trimmed.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= trimmed.size()) {
        error = "invalid plane specification '" + trimmed + "' (expected NET:LAYER, e.g. GND:In1.Cu)";
        return false;
    }
    out.net_name = trim_ws(std::string_view(trimmed).substr(0, colon));
    out.layer_name = trim_ws(std::string_view(trimmed).substr(colon + 1));
    if (out.net_name.empty() || out.layer_name.empty()) {
        error = "invalid plane specification '" + trimmed + "' (expected NET:LAYER)";
        return false;
    }
    return true;
}

bool parse_plane_specs_list(std::string_view list, std::vector<PlaneSpec>& out, std::string& error) {
    out.clear();
    std::size_t start = 0;
    while (start <= list.size()) {
        const std::size_t comma = std::min(list.find(',', start), list.size());
        const std::string_view part = list.substr(start, comma - start);
        if (!trim_ws(part).empty()) {
            PlaneSpec ps;
            if (!parse_plane_spec(part, ps, error)) return false;
            out.push_back(std::move(ps));
        }
        start = comma + 1;
    }
    if (out.empty()) {
        error = "at least one NET:LAYER specification is required";
        return false;
    }
    return true;
}

PowerRailKind classify_power_rail(const Board& board, int net_idx, int on_board_pads) {
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return PowerRailKind::None;
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    if (net.name.empty()) return PowerRailKind::None;
    if (on_board_pads < 0) {
        on_board_pads = 0;
        for (int pi : net.pads) {
            if (board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                ++on_board_pads;
            }
        }
    }
    if (on_board_pads < 2) return PowerRailKind::None;

    // Strip KiCad hierarchical path prefix (e.g. "/Power/+3V3" -> "+3V3", "/GND" -> "GND").
    std::string leaf = net.name;
    const std::size_t slash = leaf.rfind('/');
    if (slash != std::string::npos && slash + 1 < leaf.size()) leaf = leaf.substr(slash + 1);
    const std::string up = to_upper_ascii(trim_ws(leaf));
    if (up.empty()) return PowerRailKind::None;

    if (has_signal_suffix(up)) return PowerRailKind::None;

    // 1. Ground / return rails
    static constexpr std::string_view kGroundExact[] = {
        "GND", "AGND", "DGND", "PGND", "GNDA", "GNDD", "GNDP", "SGND", "CGND", "FGND",
        "VSS", "AVSS", "DVSS", "VSSA", "VSSD", "0V",   "EARTH", "PE",  "COM",  "RTN", "RETURN",
    };
    for (std::string_view g : kGroundExact) {
        if (up == g) return PowerRailKind::Ground;
    }
    if (up.find("GND") != std::string::npos || up.find("VSS") != std::string::npos) {
        return PowerRailKind::Ground;
    }

    // 2. Power supply rails by canonical naming convention
    if (is_voltage_rail_token(up) || is_named_power_token(up)) {
        return PowerRailKind::Power;
    }

    // 3. Netclass / wide-net power heuristic (requires >= 4 pads to avoid misclassifying wide RF/diff signals)
    if (on_board_pads >= 4) {
        const std::string cls_up = to_upper_ascii(net.class_name);
        if (cls_up.find("POWER") != std::string::npos || cls_up.find("PWR") != std::string::npos) {
            return PowerRailKind::Power;
        }
        if (net.width > 0.0 && board.default_width > 0.0 && net.width >= board.default_width * 1.5 - 1e-6) {
            return PowerRailKind::Power;
        }
    }
    return PowerRailKind::None;
}

PowerPlanePlanReport plan_power_planes(const Board& board, const RouterOptions& opt) {
    PowerPlanePlanReport report;
    if (!opt.auto_planes && opt.plane_specs.empty()) return report;
    report.enabled = true;

    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) {
        report.notes.push_back("power planes: board has fewer than 2 copper layers; no planes generated");
        return report;
    }

    // Precompute on-board pad counts per net.
    std::vector<int> on_board(board.nets.size(), 0);
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        for (int pi : board.nets[ni].pads) {
            if (board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                ++on_board[ni];
            }
        }
    }

    // Map layer_idx -> ordered list of net indices assigned to that layer.
    std::map<int, std::vector<int>> layer_nets;
    std::set<int> assigned_nets;

    auto add_assignment = [&](int layer_idx, int net_idx) {
        auto& vec = layer_nets[layer_idx];
        if (std::find(vec.begin(), vec.end(), net_idx) == vec.end()) {
            vec.push_back(net_idx);
        }
        assigned_nets.insert(net_idx);
    };

    // 1. Explicit --plane NET:LAYER assignments first (override auto-detection).
    for (const std::string& raw_spec : opt.plane_specs) {
        PlaneSpec ps;
        std::string err;
        if (!parse_plane_spec(raw_spec, ps, err)) {
            report.notes.push_back("power planes: " + err);
            continue;
        }
        const int ni = board.net_index(ps.net_name);
        if (ni < 0) {
            report.notes.push_back("power planes: --plane net '" + ps.net_name + "' not found on board");
            continue;
        }
        const int li = board.layer_index(ps.layer_name);
        if (li < 0) {
            report.notes.push_back("power planes: --plane layer '" + ps.layer_name + "' not found on board");
            continue;
        }
        if (on_board[static_cast<std::size_t>(ni)] == 0) {
            report.notes.push_back("power planes: --plane net '" + ps.net_name + "' has no on-board pads");
            continue;
        }
        add_assignment(li, ni);
    }

    // 2. Automatic power/GND detection and inner-layer assignment when --auto-planes is on.
    if (opt.auto_planes) {
        if (nl < 4) {
            report.notes.push_back(
                "auto-planes: board has fewer than 4 copper layers; skipping automatic inner planes "
                "(use --plane NET:LAYER for explicit planes)");
        } else {
            struct RailCand {
                int net = -1;
                int pads = 0;
                std::string name;
                PowerRailKind kind = PowerRailKind::None;
            };
            std::vector<RailCand> gnds, pwrs;
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                if (assigned_nets.count(static_cast<int>(ni))) continue;
                PowerRailKind k = classify_power_rail(board, static_cast<int>(ni), on_board[ni]);
                if (k == PowerRailKind::None && on_board[ni] >= 2) {
                    const ReconciledNetDemands rd = reconcile_net_current_demands(board, static_cast<int>(ni), opt);
                    const KiCadStackup promo_stackup = build_effective_stackup(board, opt);
                    for (const auto& dem : rd.demands) {
                        CurrentSizingConfig scfg;
                        scfg.delta_t_c = dem.temp_rise_c;
                        scfg.ambient_temp_c = dem.ambient_temp_c;
                        const TraceSizingResult tsr = required_width_for_layer_um(
                            dem.current_a, promo_stackup, board.layers.front().name, true, scfg);
                        PlanePreferenceInput ppi;
                        ppi.max_branch_current_a = dem.current_a;
                        ppi.required_trace_width_um = tsr.resolved ? tsr.width_um : 0.0;
                        ppi.pad_count = on_board[ni];
                        ppi.board_default_width_um = board.default_width > 0.0 ? board.default_width : 250.0;
                        const PlanePreferenceResult ppr = should_prefer_plane(ppi);
                        if (ppr.resolved && ppr.prefer_plane) {
                            k = PowerRailKind::Power;
                            break;
                        }
                    }
                }
                if (k == PowerRailKind::Ground) {
                    gnds.push_back({static_cast<int>(ni), on_board[ni], board.nets[ni].name, k});
                } else if (k == PowerRailKind::Power) {
                    pwrs.push_back({static_cast<int>(ni), on_board[ni], board.nets[ni].name, k});
                }
            }
            auto rail_cmp = [](const RailCand& a, const RailCand& b) {
                if (a.pads != b.pads) return a.pads > b.pads;
                return a.name < b.name;
            };
            std::sort(gnds.begin(), gnds.end(), rail_cmp);
            std::sort(pwrs.begin(), pwrs.end(), rail_cmp);

            // Inner layers are 1 .. nl - 2.
            std::vector<int> free_inner;
            for (int l = 1; l < nl - 1; ++l) {
                if (layer_nets.find(l) == layer_nets.end()) free_inner.push_back(l);
            }

            if (!free_inner.empty() && !gnds.empty()) {
                // First inner layer (In1.Cu): primary GND whole-board solid plane.
                const int gnd_layer = free_inner.front();
                free_inner.erase(free_inner.begin());
                add_assignment(gnd_layer, gnds.front().net);
                gnds.erase(gnds.begin());
            }

            // On 6+ layer boards, assign a second GND plane on the last inner layer if available and >= 2 inner layers left.
            if (free_inner.size() >= 2 && (!gnds.empty() || pwrs.size() <= 2)) {
                const int back_inner = free_inner.back();
                if (!gnds.empty()) {
                    free_inner.pop_back();
                    add_assignment(back_inner, gnds.front().net);
                    gnds.erase(gnds.begin());
                }
            }

            // Assign remaining power rails across remaining free inner layers.
            if (!free_inner.empty() && !pwrs.empty()) {
                if (free_inner.size() == 1) {
                    const int pwr_layer = free_inner.front();
                    const std::size_t take = std::min<std::size_t>(pwrs.size(), 4);
                    for (std::size_t i = 0; i < take; ++i) add_assignment(pwr_layer, pwrs[i].net);
                } else {
                    // Distribute across multiple inner layers (e.g. 6-layer board In2.Cu + In3.Cu):
                    // give top rails dedicated layers while splitting overflow rails cleanly (<= 4 per layer).
                    std::size_t idx_p = 0;
                    for (std::size_t li = 0; li < free_inner.size() && idx_p < pwrs.size(); ++li) {
                        const std::size_t rem_layers = free_inner.size() - li;
                        const std::size_t rem_rails = pwrs.size() - idx_p;
                        std::size_t take = (rem_rails <= rem_layers) ? 1 : std::min<std::size_t>(4, (rem_rails + rem_layers - 1) / rem_layers);
                        for (std::size_t t = 0; t < take && idx_p < pwrs.size(); ++t, ++idx_p) {
                            add_assignment(free_inner[li], pwrs[idx_p].net);
                        }
                    }
                }
            } else if (!free_inner.empty() && !gnds.empty()) {
                // No power rails detected, assign secondary GND rail to the remaining inner layer.
                add_assignment(free_inner.front(), gnds.front().net);
            }
        }
    }

    if (layer_nets.empty()) {
        report.notes.push_back("power planes: no eligible power/GND rails assigned");
        return report;
    }

    // 3. Build deterministic geometry for every assigned layer.
    const KiCadStackup eff_stackup = build_effective_stackup(board, opt);
    const double edge_inset = std::max(opt.edge_clearance_um, 200.0);
    const Box board_bb = board.outline_bbox();
    const double board_area_um2 = board_bb.empty() ? 0.0 : (board_bb.x1 - board_bb.x0) * (board_bb.y1 - board_bb.y0);
    double max_via_dia = 600.0;
    for (const auto& v : board.vias) max_via_dia = std::max(max_via_dia, v.diameter);

    auto make_zone_record = [&](int layer_idx, int net_idx, PlaneTopology topo,
                                int priority, std::vector<Vec2> outline) -> PlannedPlaneZone {
        PlannedPlaneZone pz;
        pz.net = net_idx;
        pz.net_name = board.nets[static_cast<std::size_t>(net_idx)].name;
        pz.layer = layer_idx;
        pz.layer_name = board.layers[static_cast<std::size_t>(layer_idx)].name;
        pz.topology = topo;
        pz.priority = priority;
        pz.clearance_um = net_raw_clearance(board, net_idx, opt);
        pz.min_thickness_um = std::min(150.0, std::max(100.0, board.default_width * 0.75));
        pz.thermal_gap_um = std::max(pz.clearance_um, 150.0);
        const double nw = board.nets[static_cast<std::size_t>(net_idx)].width > 0.0
                              ? board.nets[static_cast<std::size_t>(net_idx)].width
                              : board.default_width;
        pz.thermal_bridge_width_um = std::clamp(nw, 150.0, 350.0);
        pz.connect_pads_mode = is_solid_connect_net(opt, pz.net_name) ? "yes" : "thermal";
        const bool is_outer_l = (layer_idx == 0 || layer_idx == nl - 1);
        lookup_copper_thickness(eff_stackup, pz.layer_name, is_outer_l,
                                pz.copper_thickness_um, pz.copper_thickness_source);
        const ReconciledNetDemands rd = reconcile_net_current_demands(board, net_idx, opt);
        if (!rd.demands.empty()) {
            double worst_width_um = 0.0;
            int worst_vias = 0;
            double governing_cur_a = 0.0;
            const int via_idx = board.nets[static_cast<std::size_t>(net_idx)].via;
            const bool has_via = (via_idx >= 0 && static_cast<std::size_t>(via_idx) < board.vias.size());
            ViaBarrelSpec vspec;
            if (has_via) {
                const ViaPadstack& vps = board.vias[static_cast<std::size_t>(via_idx)];
                const double drill = vps.drill > 0.0 ? vps.drill : std::max(150.0, vps.diameter * 0.5);
                const std::string& from_l = board.layers.front().name;
                const std::string& to_l = (pz.layer_name != from_l) ? pz.layer_name : board.layers.back().name;
                vspec = make_via_barrel_spec(eff_stackup, from_l, to_l, drill, kDefaultViaPlatingUm);
            }
            for (const auto& dem : rd.demands) {
                CurrentSizingConfig scfg;
                scfg.delta_t_c = dem.temp_rise_c;
                scfg.ambient_temp_c = dem.ambient_temp_c;
                const TraceSizingResult tsr =
                    required_width_for_layer_um(dem.current_a, eff_stackup, pz.layer_name, is_outer_l, scfg);
                if (tsr.resolved && tsr.width_um > worst_width_um) {
                    worst_width_um = tsr.width_um;
                    governing_cur_a = dem.current_a;
                }
                if (has_via) {
                    const ViaCountResult vcr = required_via_count(dem.current_a, vspec, scfg, 0.85);
                    if (vcr.resolved && vcr.required_vias > worst_vias) {
                        worst_vias = vcr.required_vias;
                        if (worst_width_um == 0.0) governing_cur_a = dem.current_a;
                    }
                }
                if (governing_cur_a == 0.0 && dem.current_a > 0.0) governing_cur_a = dem.current_a;
            }
            pz.declared_current_a = governing_cur_a;
            if (worst_width_um > 0.0) {
                // Widen thermal spokes conservatively for declared high-current rails (capped at 500 um).
                pz.thermal_bridge_width_um =
                    std::clamp(std::max(pz.thermal_bridge_width_um, worst_width_um * 0.35), 150.0, 500.0);
            }
            if (worst_vias > 0) pz.required_vias = worst_vias;
        }
        pz.outline_dsn = std::move(outline);
        pz.area_mm2 = std::abs(polygon_signed_area_um2(pz.outline_dsn)) * 1e-6;
        pz.total_pads = on_board[static_cast<std::size_t>(net_idx)];
        return pz;
    };

    for (auto& [layer_idx, nets_on_layer] : layer_nets) {
        // Canonical deterministic order of nets on each layer: most pads first, then net name.
        std::sort(nets_on_layer.begin(), nets_on_layer.end(), [&](int a, int b) {
            if (on_board[static_cast<std::size_t>(a)] != on_board[static_cast<std::size_t>(b)]) {
                return on_board[static_cast<std::size_t>(a)] > on_board[static_cast<std::size_t>(b)];
            }
            return board.nets[static_cast<std::size_t>(a)].name < board.nets[static_cast<std::size_t>(b)].name;
        });

        const bool is_outer = (layer_idx == 0 || layer_idx == nl - 1);

        if (nets_on_layer.size() == 1) {
            const int ni = nets_on_layer[0];
            const auto pad_pts = on_board_pad_positions(board, ni);
            Box pbb;
            for (const Vec2& p : pad_pts) pbb.add(p);
            const double pad_margin = std::max(1500.0, 2.0 * max_via_dia + 2.0 * net_raw_clearance(board, ni, opt));
            const Box local_bb = pbb.inflated(pad_margin);
            const double local_area = local_bb.empty() ? 0.0 : (local_bb.x1 - local_bb.x0) * (local_bb.y1 - local_bb.y0);
            const PowerRailKind kind = classify_power_rail(board, ni, on_board[static_cast<std::size_t>(ni)]);

            // Use a local power pour when the rail is a compact non-GND cluster covering < 20% of the board
            // (and <= 6 pads), or an outer-layer non-GND power rail with compact extent.
            const bool want_local = (kind != PowerRailKind::Ground) && (board_area_um2 > 0.0) &&
                                    (on_board[static_cast<std::size_t>(ni)] <= 6) &&
                                    (local_area < 0.20 * board_area_um2) &&
                                    (is_outer || nl >= 6);
            if (want_local) {
                auto poly = build_local_pour_outline(board, pad_pts, edge_inset, pad_margin, {}, 0.0);
                if (poly.size() >= 3 && std::abs(polygon_signed_area_um2(poly)) >= 2.5e5) {
                    report.zones.push_back(make_zone_record(layer_idx, ni, PlaneTopology::Local, 1, std::move(poly)));
                    continue;
                }
            }
            auto poly = build_whole_board_outline(board, edge_inset);
            if (poly.size() >= 3 && std::abs(polygon_signed_area_um2(poly)) >= 2.5e5) {
                report.zones.push_back(make_zone_record(layer_idx, ni, PlaneTopology::Whole, 0, std::move(poly)));
            } else {
                report.notes.push_back("power planes: board too small for plane on " +
                                       board.layers[static_cast<std::size_t>(layer_idx)].name);
            }
        } else {
            // Multi-net split planes on one shared layer: compute clearance-separated rectilinear regions.
            double max_clr = 200.0;
            for (int ni : nets_on_layer) max_clr = std::max(max_clr, net_raw_clearance(board, ni, opt));
            const double split_gap_um = max_clr + opt.clearance_margin_um + 100.0;

            auto polys = build_split_plane_outlines(board, nets_on_layer, edge_inset, split_gap_um);
            std::vector<Shape> placed_shapes;
            for (std::size_t r = 0; r < nets_on_layer.size(); ++r) {
                const int ni = nets_on_layer[r];
                if (polys[r].size() < 3 || std::abs(polygon_signed_area_um2(polys[r])) < 2.5e5) {
                    // Fallback: try a compact local pour clear of sibling polygons on this layer.
                    const auto pad_pts = on_board_pad_positions(board, ni);
                    const double pad_margin = std::max(1200.0, 2.0 * max_via_dia + 2.0 * max_clr);
                    auto local = build_local_pour_outline(board, pad_pts, edge_inset, pad_margin,
                                                          placed_shapes, split_gap_um);
                    if (local.size() >= 3 && std::abs(polygon_signed_area_um2(local)) >= 2.5e5) {
                        placed_shapes.push_back(Shape::polygon(local));
                        report.zones.push_back(make_zone_record(layer_idx, ni, PlaneTopology::Local, 1, std::move(local)));
                    } else {
                        report.notes.push_back("power planes: net '" + board.nets[static_cast<std::size_t>(ni)].name +
                                               "' had no disjoint split area on " +
                                               board.layers[static_cast<std::size_t>(layer_idx)].name +
                                               "; left to normal routing");
                    }
                    continue;
                }
                // Verify exact clearance against every already-accepted sibling zone on this layer.
                const Shape cand = Shape::polygon(polys[r]);
                bool clearance_ok = true;
                for (const Shape& prev : placed_shapes) {
                    if (dist_shape_shape(cand, prev) < max_clr + opt.clearance_margin_um - 1e-3) {
                        clearance_ok = false;
                        break;
                    }
                }
                if (!clearance_ok) {
                    report.notes.push_back("power planes: skipped overlapping split candidate for net '" +
                                           board.nets[static_cast<std::size_t>(ni)].name + "' on " +
                                           board.layers[static_cast<std::size_t>(layer_idx)].name);
                    continue;
                }
                placed_shapes.push_back(cand);
                report.zones.push_back(make_zone_record(layer_idx, ni, PlaneTopology::Split, 1, std::move(polys[r])));
            }
        }
    }

    // 4. Populate initial direct_pads and outside_pads counts per zone.
    for (auto& pz : report.zones) {
        const Net& bn = board.nets[static_cast<std::size_t>(pz.net)];
        for (int pi : bn.pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            if (board.pad_place(pad) != PadPlace::OnBoard) continue;
            const bool inside = point_in_polygon(pad.pos, pz.outline_dsn);
            if (!inside) {
                ++pz.outside_pads;
                continue;
            }
            bool on_layer = false;
            for (const auto& cs : pad.copper) {
                if (cs.layer == -1 || cs.layer == pz.layer) {
                    on_layer = true;
                    break;
                }
            }
            if (on_layer) ++pz.direct_pads;
        }
        pz.served_pads = pz.direct_pads;
    }

    return report;
}

KiCadZone planned_zone_to_kicad(const PlannedPlaneZone& pz, std::size_t index) {
    KiCadZone z;
    z.name = "hyperroute_" + std::string(plane_topology_name(pz.topology)) + "_" + pz.net_name;
    z.net_name = pz.net_name;
    z.layers = {pz.layer_name};
    z.uuid = deterministic_zone_uuid(pz.net_name, pz.layer_name, index);
    z.is_keepout = false;
    z.priority = pz.priority;
    z.clearance_um = pz.clearance_um;
    z.min_thickness_um = pz.min_thickness_um;
    z.thermal_gap_um = pz.thermal_gap_um;
    z.thermal_bridge_width_um = pz.thermal_bridge_width_um;
    z.connect_pads_mode = pz.connect_pads_mode;
    z.hatch_pitch_um = 500.0;
    z.island_removal_mode = 0;
    z.outline_um.reserve(pz.outline_dsn.size());
    // Convert DSN coordinates (y up) -> KiCad coordinates (y down).
    for (const Vec2& p : pz.outline_dsn) {
        z.outline_um.push_back({p.x, -p.y});
    }
    return z;
}

std::vector<std::pair<std::string, double>> extract_stackup_copper_thickness_um(const KiCadStackup& stackup) {
    std::vector<std::pair<std::string, double>> out;
    if (!stackup.has_stackup) return out;
    for (const auto& cl : stackup.copper_layers) {
        if (cl.thickness_um && *cl.thickness_um > 0.0) {
            out.emplace_back(cl.canonical_name, *cl.thickness_um);
        }
    }
    return out;
}

KiCadStackup build_effective_stackup(const Board& board, const RouterOptions& opt) {
    KiCadStackup st = opt.stackup.value_or(KiCadStackup{});
    if (!opt.layer_copper_thickness_um.empty()) {
        st.has_stackup = true;
        int next_idx = static_cast<int>(st.copper_layers.size());
        for (const auto& [name, um] : opt.layer_copper_thickness_um) {
            if (!(um > 0.0) || !std::isfinite(um)) continue;
            if (st.find_copper(name) != nullptr) continue;
            StackupCopperLayer cl;
            cl.canonical_name = name;
            cl.type = "copper";
            cl.thickness_um = um;
            cl.copper_order = board.layer_index(name);
            cl.stackup_index = next_idx++;
            st.copper_layers.push_back(std::move(cl));
        }
    }
    return st;
}

int match_pad_on_net(const Board& board, int net_idx, std::string_view pin_id) {
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return -1;
    const std::string target = trim_ws(pin_id);
    if (target.empty()) return -1;
    const Net& bn = board.nets[static_cast<std::size_t>(net_idx)];
    for (int pi : bn.pads) {
        if (pi < 0 || static_cast<std::size_t>(pi) >= board.pads.size()) continue;
        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
        if (target == pad.ref + "-" + pad.pin || target == pad.ref + "." + pad.pin ||
            target == pad.ref + ":" + pad.pin) {
            return pi;
        }
    }
    return -1;
}

ReconciledNetDemands reconcile_net_current_demands(const Board& board, int net_idx, const RouterOptions& opt) {
    ReconciledNetDemands out;
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return out;
    const Net& bn = board.nets[static_cast<std::size_t>(net_idx)];

    struct ConnRec {
        int from_pi = -1;
        int to_pi = -1;
        EffectiveThermalDemand dem;
    };
    std::vector<EffectiveThermalDemand> net_level;
    std::vector<ConnRec> valid_conns;
    std::map<int, std::vector<EffectiveThermalDemand>> pad_map;

    for (const NetCurrentSpec& nc : opt.net_currents) {
        if (nc.net != bn.name) continue;
        EffectiveThermalDemand dem;
        dem.current_a = nc.current_a;
        dem.temp_rise_c = (nc.temp_rise_c > 0.0) ? nc.temp_rise_c : opt.temp_rise_c;
        dem.ambient_temp_c = nc.ambient_temp_c;
        dem.from_pin = nc.from_pin;
        dem.to_pin = nc.to_pin;

        const bool has_from = !nc.from_pin.empty();
        const bool has_to = !nc.to_pin.empty();
        if (!has_from && !has_to) {
            net_level.push_back(dem);
            out.demands.push_back(dem);
            for (int pi : bn.pads) pad_map[pi].push_back(dem);
            continue;
        }
        if (!has_from || !has_to) {
            out.unresolved_reasons.push_back("connection demand on net '" + bn.name +
                                             "' is missing an endpoint (from_pin/to_pin)");
            continue;
        }
        const int fpi = match_pad_on_net(board, net_idx, nc.from_pin);
        const int tpi = match_pad_on_net(board, net_idx, nc.to_pin);
        if (fpi < 0) {
            out.unresolved_reasons.push_back("connection endpoint '" + nc.from_pin + "' not found on net '" + bn.name + "'");
            continue;
        }
        if (tpi < 0) {
            out.unresolved_reasons.push_back("connection endpoint '" + nc.to_pin + "' not found on net '" + bn.name + "'");
            continue;
        }
        if (fpi == tpi) {
            out.unresolved_reasons.push_back("connection endpoints '" + nc.from_pin + "' and '" + nc.to_pin +
                                             "' refer to the same pad on net '" + bn.name + "'");
            continue;
        }
        valid_conns.push_back({fpi, tpi, dem});
        out.demands.push_back(dem);
        pad_map[fpi].push_back(dem);
        pad_map[tpi].push_back(dem);
    }

    if (valid_conns.size() >= 2) {
        // Count how many connections are incident to each pad to detect shared trunks / star roots.
        std::map<int, std::vector<std::size_t>> incident;
        for (std::size_t ci = 0; ci < valid_conns.size(); ++ci) {
            incident[valid_conns[ci].from_pi].push_back(ci);
            incident[valid_conns[ci].to_pi].push_back(ci);
        }
        bool has_common_root = false;
        for (const auto& [pi, cidxs] : incident) {
            if (cidxs.size() < 2) continue;
            if (cidxs.size() == valid_conns.size()) has_common_root = true;
            EffectiveThermalDemand agg;
            agg.current_a = 0.0;
            agg.temp_rise_c = std::numeric_limits<double>::infinity();
            agg.ambient_temp_c = -std::numeric_limits<double>::infinity();
            agg.from_pin = board.pads[static_cast<std::size_t>(pi)].ref + "-" +
                           board.pads[static_cast<std::size_t>(pi)].pin;
            agg.to_pin = "";
            agg.is_aggregate = true;
            for (std::size_t ci : cidxs) {
                agg.current_a += valid_conns[ci].dem.current_a;
                agg.temp_rise_c = std::min(agg.temp_rise_c, valid_conns[ci].dem.temp_rise_c);
                agg.ambient_temp_c = std::max(agg.ambient_temp_c, valid_conns[ci].dem.ambient_temp_c);
            }
            out.demands.push_back(agg);
            pad_map[pi].push_back(agg);
        }
        if (!has_common_root && net_level.empty()) {
            out.has_disjoint_multi_conn = true;
            out.unresolved_reasons.push_back(
                "multiple connection demands on net '" + bn.name +
                "' lack a shared terminal or concurrency model; declare net-level aggregate current");
            // Conservatively include full concurrent sum for plane spoke/via sizing so generated
            // plane hardware is never undersized while reporting the concurrency ambiguity.
            EffectiveThermalDemand cons;
            cons.current_a = 0.0;
            cons.temp_rise_c = std::numeric_limits<double>::infinity();
            cons.ambient_temp_c = -std::numeric_limits<double>::infinity();
            cons.is_aggregate = true;
            for (const auto& c : valid_conns) {
                cons.current_a += c.dem.current_a;
                cons.temp_rise_c = std::min(cons.temp_rise_c, c.dem.temp_rise_c);
                cons.ambient_temp_c = std::max(cons.ambient_temp_c, c.dem.ambient_temp_c);
            }
            out.demands.push_back(cons);
        }
    }

    for (auto& [pi, dlist] : pad_map) {
        out.pad_demands.emplace_back(pi, std::move(dlist));
    }
    return out;
}

}  // namespace kr
