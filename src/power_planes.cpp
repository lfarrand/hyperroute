// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/power_planes.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/bus_guidance.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"
#include "kr/router.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/zone_refiller.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"
#include "exact_raster.hpp"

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

bool is_named_power_token(std::string_view tok, bool bus) {
    // Bus protection also covers SVREF and the Q suffix on supply names.
    if (bus && tok.starts_with("SVREF")) tok.remove_prefix(1);
    static constexpr std::string_view kExactOrPrefix[] = {
        "VCC",   "VDD",   "VBUS",  "VBAT",  "VBATT", "VIN",   "VSYS",  "VOUT",
        "VREF",  "AVCC",  "DVCC",  "AVDD",  "DVDD",  "VDDIO", "VCCIO", "VCORE",
        "VCCA",  "VCCD",  "VDDA",  "VDDD",  "VPP",   "VEE",   "VLED",  "VPWR",
        "PWR",   "POWER", "VREG",  "VSUP",  "BATT",  "VDC",   "VIO",   "VDDQ",
        "VAUX",  "VANA",  "VDIG",  "VUSB",  "VCHG",  "VEXT",  "VMCU",  "VFPGA",
        "VINT",  "VMAIN",
    };
    for (std::string_view pre : kExactOrPrefix) {
        if (tok == pre) return true;
        if (tok.size() > pre.size() && starts_with_sv(tok, pre)) {
            char next = tok[pre.size()];
            if (next == '_' || next == '-' || std::isdigit(static_cast<unsigned char>(next)) ||
                next == 'A' || next == 'D' || next == 'P' || next == 'I' || next == 'O' ||
                next == 'C' || next == 'M' || (bus && next == 'Q')) {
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

// Open any enclosed forbidden holes (e.g. a sibling split rail surrounded by this rail's territory)
// by carving the shortest 1-cell-wide slit through `mask` to the exterior, penalizing cells that
// contain same-net pads. Guarantees the resulting 4-connected mask is simply connected so
// extract_rectilinear_polygon() never swallows a surrounded sibling rail's clearance moat.
void open_forbidden_holes(std::vector<uint8_t>& mask, const PlaneGrid& pg, const std::vector<Vec2>& rail_pads) {
    const int nx = pg.nx, ny = pg.ny;
    const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    if (n == 0) return;

    std::vector<uint8_t> has_pad(n, 0);
    for (const Vec2& p : rail_pads) {
        const int gx = static_cast<int>(std::floor((p.x - pg.x0) / pg.cell_um));
        const int gy = static_cast<int>(std::floor((p.y - pg.y0) / pg.cell_um));
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int xx = gx + dx, yy = gy + dy;
                if (xx >= 0 && xx < nx && yy >= 0 && yy < ny) {
                    has_pad[pg.cidx(xx, yy)] = 1;
                }
            }
        }
    }

    static constexpr int kDx4[4] = {1, -1, 0, 0};
    static constexpr int kDy4[4] = {0, 0, 1, -1};

    for (int iter = 0; iter < 16; ++iter) {
        // 1. Mark exterior (!mask reachable from grid border).
        std::vector<uint8_t> outside(n, 0);
        std::queue<int> q;
        auto push_out = [&](int x, int y) {
            const std::size_t i = pg.cidx(x, y);
            if (mask[i] || outside[i]) return;
            outside[i] = 1;
            q.push(static_cast<int>(i));
        };
        for (int x = 0; x < nx; ++x) {
            push_out(x, 0);
            push_out(x, ny - 1);
        }
        for (int y = 0; y < ny; ++y) {
            push_out(0, y);
            push_out(nx - 1, y);
        }
        while (!q.empty()) {
            const int cur = q.front();
            q.pop();
            const int x = cur % nx, y = cur / nx;
            for (int d = 0; d < 4; ++d) {
                const int xx = x + kDx4[d], yy = y + kDy4[d];
                if (xx >= 0 && xx < nx && yy >= 0 && yy < ny) push_out(xx, yy);
            }
        }

        // 2. Find first enclosed hole cell (!mask && !outside).
        int hole_seed = -1;
        for (std::size_t i = 0; i < n; ++i) {
            if (!mask[i] && !outside[i]) {
                hole_seed = static_cast<int>(i);
                break;
            }
        }
        if (hole_seed < 0) break;

        // Flood-fill this hole component.
        std::vector<uint8_t> in_hole(n, 0);
        in_hole[static_cast<std::size_t>(hole_seed)] = 1;
        q.push(hole_seed);
        std::vector<int> hole_cells;
        while (!q.empty()) {
            const int cur = q.front();
            q.pop();
            hole_cells.push_back(cur);
            const int x = cur % nx, y = cur / nx;
            for (int d = 0; d < 4; ++d) {
                const int xx = x + kDx4[d], yy = y + kDy4[d];
                if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                const std::size_t ni = pg.cidx(xx, yy);
                if (!mask[ni] && !outside[ni] && !in_hole[ni]) {
                    in_hole[ni] = 1;
                    q.push(static_cast<int>(ni));
                }
            }
        }

        // 3. Dijkstra through `mask` cells from mask cells adjacent to `in_hole` to mask cells
        //    adjacent to `outside` (or on the grid border).
        const int kInf = std::numeric_limits<int>::max() / 4;
        std::vector<int> dist(n, kInf);
        std::vector<int> parent(n, -1);
        using QEntry = std::pair<int, int>;
        std::priority_queue<QEntry, std::vector<QEntry>, std::greater<QEntry>> pq;

        for (int hc : hole_cells) {
            const int hx = hc % nx, hy = hc / nx;
            for (int d = 0; d < 4; ++d) {
                const int xx = hx + kDx4[d], yy = hy + kDy4[d];
                if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                const std::size_t ni = pg.cidx(xx, yy);
                if (!mask[ni]) continue;
                const int w = has_pad[ni] ? 100 : 1;
                if (w < dist[ni]) {
                    dist[ni] = w;
                    parent[ni] = -1;
                    pq.push({w, static_cast<int>(ni)});
                }
            }
        }

        int goal = -1;
        while (!pq.empty()) {
            const auto [cd, cur] = pq.top();
            pq.pop();
            if (cd != dist[static_cast<std::size_t>(cur)]) continue;
            const int x = cur % nx, y = cur / nx;
            bool touches_out = (x == 0 || x == nx - 1 || y == 0 || y == ny - 1);
            if (!touches_out) {
                for (int d = 0; d < 4; ++d) {
                    const int xx = x + kDx4[d], yy = y + kDy4[d];
                    if (outside[pg.cidx(xx, yy)]) {
                        touches_out = true;
                        break;
                    }
                }
            }
            if (touches_out) {
                goal = cur;
                break;
            }
            for (int d = 0; d < 4; ++d) {
                const int xx = x + kDx4[d], yy = y + kDy4[d];
                if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                const std::size_t ni = pg.cidx(xx, yy);
                if (!mask[ni]) continue;
                const int nd = cd + (has_pad[ni] ? 100 : 1);
                if (nd < dist[ni]) {
                    dist[ni] = nd;
                    parent[ni] = cur;
                    pq.push({nd, static_cast<int>(ni)});
                }
            }
        }
        if (goal < 0) break;

        for (int c = goal; c >= 0; c = parent[static_cast<std::size_t>(c)]) {
            mask[static_cast<std::size_t>(c)] = 0;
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

// Find the component id owning `p`, falling back to the nearest filled cell within
// `near_rad_um` so castellated edge pins sitting inside the board-edge inset band still score
// their adjacent plane component accurately.
int nearest_component_for_point(const std::vector<int>& comp, const PlaneGrid& pg, Vec2 p, double near_rad_um) {
    const int nx = pg.nx, ny = pg.ny;
    const int gx = static_cast<int>(std::floor((p.x - pg.x0) / pg.cell_um));
    const int gy = static_cast<int>(std::floor((p.y - pg.y0) / pg.cell_um));
    if (gx >= 0 && gx < nx && gy >= 0 && gy < ny) {
        const int cid = comp[pg.cidx(gx, gy)];
        if (cid >= 0) return cid;
    }
    if (!(near_rad_um > 0.0)) return -1;
    const int r = std::max(1, static_cast<int>(std::ceil(near_rad_um / pg.cell_um)));
    const double max_d2 = near_rad_um * near_rad_um;
    int best_cid = -1;
    double best_d2 = max_d2 + 1.0;
    const int x0 = std::max(0, gx - r), x1 = std::min(nx - 1, gx + r);
    const int y0 = std::max(0, gy - r), y1 = std::min(ny - 1, gy + r);
    for (int yy = y0; yy <= y1; ++yy) {
        for (int xx = x0; xx <= x1; ++xx) {
            const int cid = comp[pg.cidx(xx, yy)];
            if (cid < 0) continue;
            const Vec2 c = pg.cell_center(xx, yy);
            const double dx = c.x - p.x, dy = c.y - p.y;
            const double d2 = dx * dx + dy * dy;
            if (d2 < best_d2 - 1e-6) {
                best_d2 = d2;
                best_cid = cid;
            }
        }
    }
    return best_cid;
}

// Keep the single best 4-connected component of `mask`: the one covering the most `preferred_pts`
// (including castellated edge pins within `near_rad_um`), breaking ties by largest cell count,
// then lexicographically smallest seed cell.
void keep_best_component(std::vector<uint8_t>& mask, const PlaneGrid& pg,
                         const std::vector<Vec2>& preferred_pts, double near_rad_um = 1200.0) {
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
        const int cid = nearest_component_for_point(comp, pg, p, near_rad_um);
        if (cid >= 0) ++comps[static_cast<std::size_t>(cid)].pref_hits;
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

struct PourExclusion {
    std::vector<const Shape*> shapes;
    std::vector<Box> bboxes;
    const DruRuleEngine* dru = nullptr;
    int dru_layer = -1;
    int dru_net = -1;
    double gap_um = 0.0;

    bool active() const { return !shapes.empty() || dru != nullptr; }

    bool blocks(Vec2 p, double pad_um) const {
        const double req = gap_um + pad_um;
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            if (!bboxes[i].inflated(req).contains(p)) continue;
            if (point_in_shape(p, *shapes[i]) || dist_point_shape(p, *shapes[i]) < req) return true;
        }
        if (dru && dru->is_pour_blocked_at({p.x, -p.y}, req, dru_layer, dru_net)) return true;
        return false;
    }
};

PourExclusion build_pour_exclusion(const Board& board, const RouterOptions& opt, int layer_idx, int net_idx,
                                   double gap_um) {
    PourExclusion ex;
    ex.gap_um = std::max(0.0, gap_um);
    if (layer_idx < 0 || layer_idx >= static_cast<int>(board.layers.size())) return ex;
    for (const Keepout& ko : board.keepouts) {
        if (ko.kind != Keepout::Kind::All) continue;
        if (ko.allowed_net < 0 || ko.allowed_net == net_idx) continue;
        if (ko.layer >= 0 && ko.layer != layer_idx) continue;
        ex.shapes.push_back(&ko.shape);
        ex.bboxes.push_back(ko.shape.bbox());
    }
    if (opt.dru_engine) {
        int dl = opt.dru_engine->layer_index(board.layers[static_cast<std::size_t>(layer_idx)].name);
        if (dl < 0 && static_cast<int>(board.layers.size()) == opt.dru_engine->num_layers()) dl = layer_idx;
        if (dl >= 0 && opt.dru_engine->has_pour_restrictions(dl)) {
            ex.dru = opt.dru_engine;
            ex.dru_layer = dl;
            ex.dru_net = (net_idx >= 0 && static_cast<std::size_t>(net_idx) < board.nets.size())
                             ? opt.dru_engine->net_index(board.nets[static_cast<std::size_t>(net_idx)].name)
                             : -1;
        }
    }
    return ex;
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
        const PadPlace place = board.pad_place(pad);
        if (place == PadPlace::OnBoard ||
            (place == PadPlace::AcrossEdge && board.inside_outline(pad.pos))) {
            pts.push_back(pad.pos);
        }
    }
    return pts;
}

// Build a local pour around `pad_pts`, clipped to the inset board outline and kept at least
// `sep_gap_um` away from `sibling_polys` and any foreign protected areas on the same layer.
std::vector<Vec2> build_local_pour_outline(const Board& board, const std::vector<Vec2>& pad_pts,
                                           double edge_inset, double pad_margin_um,
                                           const std::vector<Shape>& sibling_polys, double sep_gap_um,
                                           const PourExclusion* excl = nullptr) {
    if (pad_pts.empty()) return {};
    const bool has_excl = (excl != nullptr && excl->active());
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

    // Fast exact rectangle when board is rectangular, no cutouts, no sibling zones, and no foreign exclusions.
    Box rect;
    if (!has_excl && sibling_polys.empty() && board.cutouts.empty() &&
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
            bool blocked = has_excl && excl->blocks(c, cell_half_diag);
            for (const Shape& sp : sibling_polys) {
                if (blocked) break;
                if (point_in_shape(c, sp) || dist_point_shape(c, sp) < sep_gap_um + cell_half_diag) {
                    blocked = true;
                }
            }
            if (blocked) {
                forbid[ci] = 1;
                continue;
            }
            mask[ci] = 1;
        }
    }
    fill_mask_holes(mask, pg.nx, pg.ny, &forbid);
    open_forbidden_holes(mask, pg, pad_pts);
    remove_diagonal_pinches(mask, pg.nx, pg.ny);
    keep_best_component(mask, pg, pad_pts);
    return extract_rectilinear_polygon(mask, pg);
}

// Extract the primary 4-connected component of `mask` plus any significant secondary
// component (>= 2 rail pads and >= 1.5 mm^2) as clean hole-free rectilinear polygons.
std::vector<std::vector<Vec2>> extract_split_component_polygons(
    const std::vector<uint8_t>& mask,
    const PlaneGrid& pg,
    const std::vector<Vec2>& rail_pads,
    double near_rad_um) {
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
    if (comps.empty()) return {};

    for (const Vec2& p : rail_pads) {
        const int cid = nearest_component_for_point(comp, pg, p, near_rad_um);
        if (cid >= 0) ++comps[static_cast<std::size_t>(cid)].pref_hits;
    }

    std::sort(comps.begin(), comps.end(), [](const CompInfo& a, const CompInfo& b) {
        if (a.pref_hits != b.pref_hits) return a.pref_hits > b.pref_hits;
        if (a.cells != b.cells) return a.cells > b.cells;
        return a.first_cell < b.first_cell;
    });

    const double cell_area_mm2 = (pg.cell_um * pg.cell_um) * 1e-6;
    std::vector<std::vector<Vec2>> out;
    for (std::size_t ci = 0; ci < comps.size(); ++ci) {
        const double area_mm2 = static_cast<double>(comps[ci].cells) * cell_area_mm2;
        if (ci > 0 && (comps[ci].pref_hits < 2 || area_mm2 < 1.5)) continue;
        std::vector<uint8_t> cmask(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            if (comp[i] == comps[ci].id) cmask[i] = 1;
        }
        auto poly = extract_rectilinear_polygon(cmask, pg);
        if (poly.size() >= 3 && std::abs(polygon_signed_area_um2(poly)) >= 2.5e5) {
            out.push_back(std::move(poly));
        }
    }
    return out;
}

std::vector<std::vector<Vec2>> build_whole_board_outlines_excluding(
    const Board& board, double edge_inset, const std::vector<Vec2>& pad_pts, const PourExclusion& excl) {
    if (!excl.active()) {
        auto poly = build_whole_board_outline(board, edge_inset);
        if (poly.size() >= 3) return {std::move(poly)};
        return {};
    }
    Box bb = board.outline_bbox();
    if (bb.empty()) {
        for (const Pad& pad : board.pads) bb.add(pad.pos);
        if (bb.empty()) return {};
        bb = bb.inflated(1000.0);
    }
    const double max_dim = std::max(bb.x1 - bb.x0, bb.y1 - bb.y0);
    const PlaneGrid pg = make_plane_grid(bb, max_dim / 140.0, 22000);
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
            if (excl.blocks(pg.cell_center(x, y), cell_half_diag)) {
                forbid[ci] = 1;
                continue;
            }
            mask[ci] = 1;
        }
    }
    fill_mask_holes(mask, pg.nx, pg.ny, &forbid);
    open_forbidden_holes(mask, pg, pad_pts);
    remove_diagonal_pinches(mask, pg.nx, pg.ny);
    return extract_split_component_polygons(mask, pg, pad_pts, edge_inset + 800.0);
}

// Build K >= 2 non-overlapping, clearance-separated geodesic Voronoi split-plane polygon sets
// on one layer. Multi-source 8-connected Dijkstra routes ownership around concave board cutouts
// and slots rather than leaping across voids, snaps castellated edge pins inside the edge-inset
// band to their nearest valid inset cell, and preserves significant multi-component territories.
std::vector<std::vector<std::vector<Vec2>>> build_split_plane_outlines_multi(
    const Board& board,
    const std::vector<int>& rail_nets,
    double edge_inset,
    double split_gap_um,
    int layer_idx = -1,
    const RouterOptions* opt = nullptr) {
    const std::size_t k_rails = rail_nets.size();
    std::vector<std::vector<std::vector<Vec2>>> result(k_rails);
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

    std::vector<uint8_t> valid_cell(n, 0);
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            if (cell_inside_inset_board(board, pg, x, y, edge_inset)) {
                valid_cell[pg.cidx(x, y)] = 1;
            }
        }
    }

    // Geodesic multi-source 8-connected Dijkstra with deterministic integer distance keys (nm).
    const long long kInfDist = std::numeric_limits<long long>::max() / 4;
    std::vector<long long> best_dist(n, kInfDist);
    std::vector<int16_t> orig_owner(n, -1);
    using QKey = std::tuple<long long, int, int>;  // (dist_nm, rail_idx, cell_idx)
    std::priority_queue<QKey, std::vector<QKey>, std::greater<QKey>> pq;

    const double snap_rad_um = edge_inset + 2500.0;
    const int snap_r_cells = std::max(2, static_cast<int>(std::ceil(snap_rad_um / pg.cell_um)));
    const double snap_rad2 = snap_rad_um * snap_rad_um;

    auto try_seed = [&](std::size_t ci, long long dist_nm, int r) {
        if (dist_nm < best_dist[ci] || (dist_nm == best_dist[ci] && (orig_owner[ci] < 0 || r < orig_owner[ci]))) {
            best_dist[ci] = dist_nm;
            orig_owner[ci] = static_cast<int16_t>(r);
            pq.push({dist_nm, r, static_cast<int>(ci)});
        }
    };

    for (std::size_t r = 0; r < k_rails; ++r) {
        for (const Vec2& p : rail_pads[r]) {
            const int gx = static_cast<int>(std::floor((p.x - pg.x0) / pg.cell_um));
            const int gy = static_cast<int>(std::floor((p.y - pg.y0) / pg.cell_um));
            if (gx >= 0 && gx < nx && gy >= 0 && gy < ny && valid_cell[pg.cidx(gx, gy)]) {
                const Vec2 cc = pg.cell_center(gx, gy);
                const long long d0 = std::llround(norm(cc - p) * 1000.0);
                try_seed(pg.cidx(gx, gy), d0, static_cast<int>(r));
                continue;
            }
            // Castellated edge pin or pad beside a concave cutout: snap to nearest valid inset cell.
            int best_x = -1, best_y = -1;
            double best_d2 = snap_rad2 + 1.0;
            const int x0 = std::max(0, gx - snap_r_cells), x1 = std::min(nx - 1, gx + snap_r_cells);
            const int y0 = std::max(0, gy - snap_r_cells), y1 = std::min(ny - 1, gy + snap_r_cells);
            for (int yy = y0; yy <= y1; ++yy) {
                for (int xx = x0; xx <= x1; ++xx) {
                    if (!valid_cell[pg.cidx(xx, yy)]) continue;
                    const Vec2 cc = pg.cell_center(xx, yy);
                    const double dx = cc.x - p.x, dy = cc.y - p.y;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < best_d2 - 1e-6) {
                        best_d2 = d2;
                        best_x = xx;
                        best_y = yy;
                    }
                }
            }
            if (best_x >= 0) {
                const long long d0 = std::llround(std::sqrt(best_d2) * 1000.0);
                try_seed(pg.cidx(best_x, best_y), d0, static_cast<int>(r));
            }
        }
    }

    static constexpr int kDx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int kDy8[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    const long long step_ortho = std::max<long long>(1, std::llround(pg.cell_um * 1000.0));
    const long long step_diag = std::max<long long>(1, std::llround(pg.cell_um * 1414.2135623730951));

    while (!pq.empty()) {
        const auto [cd, r, cur] = pq.top();
        pq.pop();
        const std::size_t u = static_cast<std::size_t>(cur);
        if (cd != best_dist[u] || r != orig_owner[u]) continue;
        const int cx = cur % nx, cy = cur / nx;
        for (int d = 0; d < 8; ++d) {
            const int xx = cx + kDx8[d], yy = cy + kDy8[d];
            if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
            const std::size_t v = pg.cidx(xx, yy);
            if (!valid_cell[v]) continue;
            if (d >= 4) {
                // Never jump diagonally across a concave cutout corner pinch.
                if (!valid_cell[pg.cidx(xx, cy)] && !valid_cell[pg.cidx(cx, yy)]) continue;
            }
            const long long nd = cd + (d < 4 ? step_ortho : step_diag);
            if (nd < best_dist[v] || (nd == best_dist[v] && r < orig_owner[v])) {
                best_dist[v] = nd;
                orig_owner[v] = static_cast<int16_t>(r);
                pq.push({nd, r, static_cast<int>(v)});
            }
        }
    }

    // Fallback for any disconnected board island that had no seed cell reachable via geodesic walk.
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            const std::size_t ci = pg.cidx(x, y);
            if (!valid_cell[ci] || orig_owner[ci] >= 0) continue;
            const Vec2 c = pg.cell_center(x, y);
            int best_r = -1;
            double best_d2 = std::numeric_limits<double>::infinity();
            for (std::size_t r = 0; r < k_rails; ++r) {
                for (const Vec2& p : rail_pads[r]) {
                    const double dx = c.x - p.x, dy = c.y - p.y;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < best_d2 - 1e-6) {
                        best_d2 = d2;
                        best_r = static_cast<int>(r);
                    }
                }
            }
            orig_owner[ci] = static_cast<int16_t>(best_r);
        }
    }

    // Erode each region away from every cell belonging to a different rail using exact cell-square
    // distance so surviving squares of different rails are strictly separated by >= split_gap_um.
    const double half_gap = 0.5 * split_gap_um;
    const double half_gap2 = half_gap * half_gap;
    const int r_cells = std::max(1, static_cast<int>(std::ceil(half_gap / pg.cell_um)) + 1);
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
                const int ady = std::abs(yy - y);
                const double dy_sq = static_cast<double>(std::max(0, ady - 1)) * pg.cell_um;
                for (int xx = x0; xx <= x1; ++xx) {
                    const int16_t o2 = orig_owner[pg.cidx(xx, yy)];
                    if (o2 < 0 || o2 == own) continue;
                    const int adx = std::abs(xx - x);
                    if (adx <= 1 && ady <= 1) {
                        too_close = true;
                        break;
                    }
                    const double dx_sq = static_cast<double>(std::max(0, adx - 1)) * pg.cell_um;
                    if (dx_sq * dx_sq + dy_sq * dy_sq <= half_gap2 + 1e-6) {
                        too_close = true;
                        break;
                    }
                }
            }
            if (too_close) kept_owner[ci] = -1;
        }
    }

    const double near_pad_rad = edge_inset + 800.0;
    const double cell_half_diag = pg.cell_um * 0.7071067811865476;
    for (std::size_t r = 0; r < k_rails; ++r) {
        PourExclusion excl;
        if (opt && layer_idx >= 0) {
            excl = build_pour_exclusion(board, *opt, layer_idx, rail_nets[r], split_gap_um);
        }
        std::vector<uint8_t> mask(n, 0);
        std::vector<uint8_t> forbid(n, 0);
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const std::size_t i = pg.cidx(x, y);
                if (kept_owner[i] == static_cast<int16_t>(r) &&
                    (!excl.active() || !excl.blocks(pg.cell_center(x, y), cell_half_diag))) {
                    mask[i] = 1;
                } else {
                    forbid[i] = 1;
                }
            }
        }
        fill_mask_holes(mask, nx, ny, &forbid);
        open_forbidden_holes(mask, pg, rail_pads[r]);
        remove_diagonal_pinches(mask, nx, ny);
        result[r] = extract_split_component_polygons(mask, pg, rail_pads[r], near_pad_rad);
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

static PowerRailKind classify_rail_name(std::string_view name, bool bus) {
    // Strip KiCad hierarchical path prefix (e.g. "/Power/+3V3" -> "+3V3", "/GND" -> "GND").
    std::string_view leaf = name;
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
    if (is_voltage_rail_token(up) || is_named_power_token(up, bus)) {
        return PowerRailKind::Power;
    }

    return PowerRailKind::None;
}

bool is_power_or_ground_net_name(std::string_view net_name) {
    return classify_rail_name(net_name, /*bus=*/true) != PowerRailKind::None;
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

    const auto kind = classify_rail_name(net.name, /*bus=*/false);
    if (kind != PowerRailKind::None) return kind;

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
    if (!opt.protected_areas.empty()) {
        Board protected_board = board;
        apply_protected_areas(protected_board, opt.protected_areas);
        RouterOptions clean = opt;
        clean.protected_areas.clear();
        return plan_power_planes(protected_board, clean);
    }
    PowerPlanePlanReport report;
    if (!opt.auto_planes && opt.plane_specs.empty() && !opt.power_stage_pours && opt.zone_families.empty()) return report;
    report.enabled = true;

    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) {
        report.notes.push_back("power planes: board has fewer than 2 copper layers; no planes generated");
        return report;
    }

    const auto protected_net = [&](const std::string& name) {
        return std::find(opt.protected_nets.begin(), opt.protected_nets.end(), name) != opt.protected_nets.end();
    };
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
    std::set<std::pair<int, int>> explicit_assignments;
    int auto_outer_layer = -1;
    int auto_outer_net = -1;

    auto add_assignment = [&](int layer_idx, int net_idx, bool is_explicit = false) {
        auto& vec = layer_nets[layer_idx];
        if (std::find(vec.begin(), vec.end(), net_idx) == vec.end()) {
            vec.push_back(net_idx);
        }
        assigned_nets.insert(net_idx);
        if (is_explicit) explicit_assignments.insert({layer_idx, net_idx});
    };

    // 1. Explicit --plane NET:LAYER assignments first (override auto-detection).
    for (const std::string& raw_spec : opt.plane_specs) {
        PlaneSpec ps;
        std::string err;
        if (!parse_plane_spec(raw_spec, ps, err)) {
            report.notes.push_back("power planes: " + err);
            continue;
        }
        if (protected_net(ps.net_name)) continue;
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
        if (!opt.allow_split_planes && layer_nets.count(li) && layer_nets.at(li).front() != ni) {
            report.notes.push_back("Split planes are off. Omitted " + raw_spec);
            continue;
        }
        add_assignment(li, ni, /*is_explicit=*/true);
    }

    // 2. Automatic power/GND detection and layer assignment when --auto-planes is on.
    if (opt.auto_planes) {
        if (nl == 2) {
            // Safe 2-layer outer GND pour mode (P2-7): assign primary GND to B.Cu (verified post-route
            // by P0-1 island flood-fill & automatic bridge stitching, rolling back if unstitchable).
            struct GroundCand {
                int net = -1;
                int pads = 0;
                std::string name;
            };
            std::vector<GroundCand> gnds;
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                if (assigned_nets.count(static_cast<int>(ni)) || protected_net(board.nets[ni].name)) continue;
                if (on_board[ni] < 2) continue;
                if (classify_power_rail(board, static_cast<int>(ni), on_board[ni]) == PowerRailKind::Ground) {
                    gnds.push_back({static_cast<int>(ni), on_board[ni], board.nets[ni].name});
                }
            }
            std::sort(gnds.begin(), gnds.end(), [](const GroundCand& a, const GroundCand& b) {
                if (a.pads != b.pads) return a.pads > b.pads;
                return a.name < b.name;
            });
            const int bcu_idx = nl - 1;
            if (!gnds.empty() && layer_nets.find(bcu_idx) == layer_nets.end()) {
                add_assignment(bcu_idx, gnds.front().net);
                auto_outer_layer = bcu_idx;
                auto_outer_net = gnds.front().net;
            } else if (gnds.empty() && layer_nets.empty()) {
                report.notes.push_back(
                    "auto-planes: 2-layer board has no eligible ground rail (>= 2 pads) for B.Cu pour");
            }
        } else {
            struct RailCand {
                int net = -1;
                int pads = 0;
                std::string name;
                PowerRailKind kind = PowerRailKind::None;
            };
            std::vector<RailCand> gnds, pwrs;
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                if (assigned_nets.count(static_cast<int>(ni)) || protected_net(board.nets[ni].name)) continue;
                PowerRailKind k = classify_power_rail(board, static_cast<int>(ni), on_board[ni]);
                if (k == PowerRailKind::None && on_board[ni] >= 2) {
                    const ReconciledNetDemands rd = reconcile_net_current_demands(board, static_cast<int>(ni), opt);
                    const KiCadStackup promo_stackup = build_effective_stackup(board, opt);
                    for (const auto& dem : rd.demands) {
                        CurrentSizingConfig scfg;
                        scfg.use_current_planes(opt.current_planes);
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
                if (!opt.allow_split_planes) {
                    for (std::size_t i = 0; i < std::min(pwrs.size(), free_inner.size()); ++i)
                        add_assignment(free_inner[i], pwrs[i].net);
                } else if (free_inner.size() == 1) {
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

    if (layer_nets.empty() && !opt.power_stage_pours && opt.zone_families.empty()) {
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
        pz.connect_pads_mode = is_solid_connect_net(opt, pz.net_name)
                                   ? "yes"
                                   : (opt.plane_thru_hole_only ? "thru_hole_only" : "thermal");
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
                scfg.use_current_planes(opt.current_planes);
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

        if (nets_on_layer.size() > 1) {
            // Auto-split usefulness floor (P0-3): drop scattered tiny auto-assigned rails whose
            // Voronoi sliver covers < 10 mm^2 and < 3 pads and < 50% of the rail's pads so
            // primary rails reclaim contiguous area and scattered rails route cleanly as traces.
            // Explicit --plane specs are never dropped by this filter.
            double pre_clr = 200.0;
            for (int ni : nets_on_layer) pre_clr = std::max(pre_clr, net_raw_clearance(board, ni, opt));
            const double pre_gap = pre_clr + opt.clearance_margin_um + 100.0;
            bool pruned = true;
            while (pruned && nets_on_layer.size() > 1) {
                pruned = false;
                auto test_polys =
                    build_split_plane_outlines_multi(board, nets_on_layer, edge_inset, pre_gap, layer_idx, &opt);
                std::vector<int> kept_nets;
                for (std::size_t r = 0; r < nets_on_layer.size(); ++r) {
                    const int ni = nets_on_layer[r];
                    if (explicit_assignments.count({layer_idx, ni})) {
                        kept_nets.push_back(ni);
                        continue;
                    }
                    double area_mm2 = 0.0;
                    for (const auto& poly : test_polys[r]) {
                        if (poly.size() >= 3) area_mm2 += std::abs(polygon_signed_area_um2(poly)) * 1e-6;
                    }
                    int pads_in = 0;
                    for (const Vec2& pt : on_board_pad_positions(board, ni)) {
                        for (const auto& poly : test_polys[r]) {
                            if (poly.size() >= 3 &&
                                (point_in_polygon(pt, poly) || dist_point_polyline_closed(pt, poly) <= edge_inset + 250.0)) {
                                ++pads_in;
                                break;
                            }
                        }
                    }
                    const int tot_p = on_board[static_cast<std::size_t>(ni)];
                    const bool useful = !test_polys[r].empty() &&
                                        (area_mm2 >= 10.0 || pads_in >= 3 || (tot_p > 0 && pads_in * 2 >= tot_p));
                    if (useful) {
                        kept_nets.push_back(ni);
                    } else {
                        report.notes.push_back("auto-planes: left scattered rail '" +
                                               board.nets[static_cast<std::size_t>(ni)].name +
                                               "' to trace routing (split region too small on " +
                                               board.layers[static_cast<std::size_t>(layer_idx)].name + ")");
                        pruned = true;
                    }
                }
                if (pruned) {
                    nets_on_layer = std::move(kept_nets);
                }
            }
        }
        if (nets_on_layer.empty()) continue;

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
            const double excl_gap = net_raw_clearance(board, ni, opt) + opt.clearance_margin_um;
            const PourExclusion excl = build_pour_exclusion(board, opt, layer_idx, ni, excl_gap);
            if (want_local) {
                auto poly = build_local_pour_outline(board, pad_pts, edge_inset, pad_margin, {}, 0.0, &excl);
                if (poly.size() >= 3 && std::abs(polygon_signed_area_um2(poly)) >= 2.5e5) {
                    PlannedPlaneZone pz = make_zone_record(layer_idx, ni, PlaneTopology::Local, 1, std::move(poly));
                    pz.auto_outer_pour = (layer_idx == auto_outer_layer && ni == auto_outer_net);
                    report.zones.push_back(std::move(pz));
                    continue;
                }
            }
            auto polys = build_whole_board_outlines_excluding(board, edge_inset, pad_pts, excl);
            bool any_emitted = false;
            for (auto& poly : polys) {
                if (poly.size() >= 3 && std::abs(polygon_signed_area_um2(poly)) >= 2.5e5) {
                    PlannedPlaneZone pz = make_zone_record(layer_idx, ni, PlaneTopology::Whole, 0, std::move(poly));
                    pz.auto_outer_pour = (layer_idx == auto_outer_layer && ni == auto_outer_net);
                    report.zones.push_back(std::move(pz));
                    any_emitted = true;
                }
            }
            if (!any_emitted) {
                report.notes.push_back("power planes: board too small for plane on " +
                                       board.layers[static_cast<std::size_t>(layer_idx)].name);
            }
        } else {
            // Multi-net split planes on one shared layer: compute clearance-separated rectilinear regions.
            double max_clr = 200.0;
            for (int ni : nets_on_layer) max_clr = std::max(max_clr, net_raw_clearance(board, ni, opt));
            const double split_gap_um = max_clr + opt.clearance_margin_um + 100.0;

            auto polys_multi =
                build_split_plane_outlines_multi(board, nets_on_layer, edge_inset, split_gap_um, layer_idx, &opt);
            std::vector<std::pair<int, Shape>> placed_shapes;  // (net_idx, shape)
            auto try_local_fallback = [&](int ni) -> bool {
                const auto pad_pts = on_board_pad_positions(board, ni);
                const double pad_margin = std::max(1200.0, 2.0 * max_via_dia + 2.0 * max_clr);
                std::vector<Shape> foreign_shapes;
                for (const auto& [pni, psh] : placed_shapes) {
                    if (pni != ni) foreign_shapes.push_back(psh);
                }
                const PourExclusion excl = build_pour_exclusion(board, opt, layer_idx, ni, split_gap_um);
                auto local = build_local_pour_outline(board, pad_pts, edge_inset, pad_margin,
                                                      foreign_shapes, split_gap_um, &excl);
                if (local.size() < 3 || std::abs(polygon_signed_area_um2(local)) < 2.5e5) return false;
                const Shape lcand = Shape::polygon(local);
                for (const auto& [pni, prev] : placed_shapes) {
                    if (pni == ni) continue;
                    if (dist_shape_shape(lcand, prev) < max_clr + opt.clearance_margin_um - 1e-3) return false;
                }
                placed_shapes.push_back({ni, lcand});
                report.zones.push_back(make_zone_record(layer_idx, ni, PlaneTopology::Local, 1, std::move(local)));
                return true;
            };

            for (std::size_t r = 0; r < nets_on_layer.size(); ++r) {
                const int ni = nets_on_layer[r];
                std::vector<std::vector<Vec2>> accepted_polys;
                for (auto& cand_poly : polys_multi[r]) {
                    if (cand_poly.size() < 3 || std::abs(polygon_signed_area_um2(cand_poly)) < 2.5e5) continue;
                    const Shape cand = Shape::polygon(cand_poly);
                    bool clearance_ok = true;
                    for (const auto& [pni, prev] : placed_shapes) {
                        if (pni == ni) continue;
                        if (dist_shape_shape(cand, prev) < max_clr + opt.clearance_margin_um - 1e-3) {
                            clearance_ok = false;
                            break;
                        }
                    }
                    if (!clearance_ok) continue;
                    placed_shapes.push_back({ni, cand});
                    accepted_polys.push_back(cand_poly);
                    report.zones.push_back(make_zone_record(layer_idx, ni, PlaneTopology::Split, 1, std::move(cand_poly)));
                }
                if (accepted_polys.empty()) {
                    if (!try_local_fallback(ni)) {
                        report.notes.push_back("power planes: net '" + board.nets[static_cast<std::size_t>(ni)].name +
                                               "' had no disjoint split area on " +
                                               board.layers[static_cast<std::size_t>(layer_idx)].name +
                                               "; left to normal routing");
                    }
                    continue;
                }
                // Record split-plane bridge channels between multi-component zones of the same rail.
                for (std::size_t a = 0; a + 1 < accepted_polys.size(); ++a) {
                    double best_d = std::numeric_limits<double>::infinity();
                    Vec2 best_pa{}, best_pb{};
                    for (const Vec2& pa : accepted_polys[a]) {
                        for (const Vec2& pb : accepted_polys[a + 1]) {
                            const double d = norm(pa - pb);
                            if (d < best_d - 1e-6) {
                                best_d = d;
                                best_pa = pa;
                                best_pb = pb;
                            }
                        }
                    }
                    if (std::isfinite(best_d)) {
                        report.split_bridge_channels.push_back(
                            {board.nets[static_cast<std::size_t>(ni)].name,
                             board.layers[static_cast<std::size_t>(layer_idx)].name,
                             best_pa, best_pb, best_d});
                        ++report.bridge_channels_detected;
                    }
                }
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

    // 5. Terminal-aware power-stage polygon bridges & priority-nested zone families (Item 192).
    if (opt.power_stage_pours || !opt.zone_families.empty()) {
        PowerStageSynthesisReport ps = synthesize_power_stage_pours(board, opt, opt.zone_families);
        for (const auto& msg : ps.notes) report.notes.push_back(msg);
        for (const auto& ref : ps.refusals) report.notes.push_back("power stage refusal: " + ref);
        if (!ps.zones.empty()) {
            // Remove any auto-generated whole-board zone on a (net, layer) superseded by a zone family.
            std::set<std::pair<int, int>> covered;
            for (const auto& pz : ps.zones) {
                if (!pz.layers.empty()) {
                    for (int li : pz.layers) covered.insert({pz.net, li});
                } else {
                    covered.insert({pz.net, pz.layer});
                }
            }
            report.zones.erase(
                std::remove_if(report.zones.begin(), report.zones.end(), [&](const PlannedPlaneZone& ez) {
                    return ez.family_id.empty() && covered.count({ez.net, ez.layer}) > 0;
                }),
                report.zones.end());
            for (auto& pz : ps.zones) report.zones.push_back(std::move(pz));
            for (auto& cl : ps.transfer_clusters) report.transfer_clusters.push_back(std::move(cl));
            report.resolved_zone_families = std::move(ps.families);
        }
    }

    return report;
}

KiCadZone planned_zone_to_kicad(const PlannedPlaneZone& pz, std::size_t index) {
    KiCadZone z;
    z.name = pz.zone_name.empty()
                 ? ("hyperroute_" + std::string(plane_topology_name(pz.topology)) + "_" + pz.net_name)
                 : pz.zone_name;
    z.net_name = pz.net_name;
    if (pz.layer_names.size() > 1) {
        z.layers = pz.layer_names;
        std::string joined;
        for (std::size_t li = 0; li < pz.layer_names.size(); ++li) {
            if (li > 0) joined.push_back(',');
            joined += pz.layer_names[li];
        }
        z.uuid = deterministic_zone_uuid(pz.net_name, joined, index);
    } else {
        z.layers = {pz.layer_name};
        z.uuid = deterministic_zone_uuid(pz.net_name, pz.layer_name, index);
    }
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

NetWidthStepPlan plan_net_width_steps(
    const Board& board,
    int net_idx,
    const RouterOptions& opt,
    const CurrentSizingConfig& base_cfg) {
    NetWidthStepPlan plan;
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return plan;
    const Net& bn = board.nets[static_cast<std::size_t>(net_idx)];
    plan.net_name = bn.name;

    const ReconciledNetDemands rd = reconcile_net_current_demands(board, net_idx, opt);
    plan.unresolved_reasons = rd.unresolved_reasons;
    plan.has_disjoint_multi_conn = rd.has_disjoint_multi_conn;
    if (rd.demands.empty() || board.layers.empty()) return plan;

    const KiCadStackup stackup = build_effective_stackup(board, opt);
    const std::size_t nl = board.layers.size();
    std::vector<LayerSpecInput> layers;
    layers.reserve(nl);
    for (std::size_t l = 0; l < nl; ++l) {
        layers.push_back({board.layers[l].name, l == 0 || l + 1 == nl});
    }

    const double nominal_w = bn.width > 0.0 ? bn.width : (board.default_width > 0.0 ? board.default_width : 250.0);
    const double hard_floor = bn.min_width;
    const double upu = board.units_per_um();

    plan.branches.reserve(rd.demands.size());
    for (const EffectiveThermalDemand& dem : rd.demands) {
        CurrentSizingConfig cfg = base_cfg;
        cfg.use_current_planes(opt.current_planes);
        cfg.delta_t_c = dem.temp_rise_c;
        cfg.ambient_temp_c = dem.ambient_temp_c;
        BranchWidthStep bstep = compute_layer_width_steps(
            bn.name, dem.current_a, stackup, layers, nominal_w, hard_floor,
            cfg, upu, dem.from_pin, dem.to_pin, dem.is_aggregate);
        plan.branches.push_back(std::move(bstep));
    }

    // Build per-layer governing envelope (maximum required width across resolved branches).
    plan.governing_per_layer.resize(nl);
    for (std::size_t l = 0; l < nl; ++l) {
        LayerWidthStep& gov = plan.governing_per_layer[l];
        gov.layer_name = layers[l].layer_name;
        gov.is_outer = layers[l].is_outer;
        bool found = false;
        for (const BranchWidthStep& br : plan.branches) {
            if (l >= br.per_layer.size()) continue;
            const LayerWidthStep& st = br.per_layer[l];
            if (!st.resolved) continue;
            if (!found || st.required_width_um > gov.required_width_um) {
                gov = st;
                found = true;
            }
        }
    }
    return plan;
}

namespace {

PlaneGrid make_raster_grid(const Box& bb, double target_cell_um, int max_cells) {
    PlaneGrid pg;
    const double w = std::max(1.0, bb.x1 - bb.x0);
    const double h = std::max(1.0, bb.y1 - bb.y0);
    double c = std::clamp(target_cell_um, 50.0, 500.0);
    while ((std::ceil(w / c) + 2.0) * (std::ceil(h / c) + 2.0) > static_cast<double>(max_cells)) {
        c *= 1.15;
    }
    pg.cell_um = c;
    pg.nx = std::max(1, static_cast<int>(std::ceil(w / c)));
    pg.ny = std::max(1, static_cast<int>(std::ceil(h / c)));
    pg.x0 = 0.5 * (bb.x0 + bb.x1) - 0.5 * pg.nx * c;
    pg.y0 = 0.5 * (bb.y0 + bb.y1) - 0.5 * pg.ny * c;
    return pg;
}

struct ZoneRaster {
    std::size_t zone_idx = 0;
    int layer = -1;
    PlaneGrid pg;
    std::vector<uint8_t> in_zone;
    std::vector<uint8_t> surviving;
    std::vector<int> comp_id;       // per cell: 0..island_cells.size()-1, or -1
    std::vector<int> island_cells;  // cell count per island
    int total_zone_cells = 0;
    int surviving_count = 0;
    int main_island = -1;
    std::set<int> solid_upgraded_pads;  // board pad indices upgraded to solid connect
    std::map<int, std::pair<double, double>> relaxed_pad_thermals;  // pad_idx -> (gap_um, spoke_w_um)
    std::map<int, std::array<bool, 4>> valid_pad_spokes;  // per-pad unobstructed cardinal spokes
};

void flood_fill_zone_raster(ZoneRaster& zr) {
    const int nx = zr.pg.nx, ny = zr.pg.ny;
    const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    zr.comp_id.assign(n, -1);
    zr.island_cells.clear();
    zr.surviving_count = 0;
    zr.main_island = -1;

    static constexpr int kDx4[4] = {1, -1, 0, 0};
    static constexpr int kDy4[4] = {0, 0, 1, -1};
    std::queue<int> q;
    int best_cells = -1;

    for (std::size_t i = 0; i < n; ++i) {
        if (!zr.surviving[i]) continue;
        ++zr.surviving_count;
        if (zr.comp_id[i] >= 0) continue;
        const int cid = static_cast<int>(zr.island_cells.size());
        int cnt = 0;
        zr.comp_id[i] = cid;
        q.push(static_cast<int>(i));
        while (!q.empty()) {
            const int cur = q.front();
            q.pop();
            ++cnt;
            const int x = cur % nx, y = cur / nx;
            for (int d = 0; d < 4; ++d) {
                const int xx = x + kDx4[d], yy = y + kDy4[d];
                if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                const std::size_t ni = zr.pg.cidx(xx, yy);
                if (zr.surviving[ni] && zr.comp_id[ni] < 0) {
                    zr.comp_id[ni] = cid;
                    q.push(static_cast<int>(ni));
                }
            }
        }
        zr.island_cells.push_back(cnt);
        if (cnt > best_cells) {
            best_cells = cnt;
            zr.main_island = cid;
        }
    }
}

void simplify_polyline(std::vector<Vec2>& pts) {
    if (pts.size() <= 2) return;
    std::vector<Vec2> out;
    out.reserve(pts.size());
    out.push_back(pts.front());
    for (std::size_t i = 1; i + 1 < pts.size(); ++i) {
        const Vec2& a = out.back();
        const Vec2& b = pts[i];
        const Vec2& c = pts[i + 1];
        if (norm(b - a) < 1e-3) continue;
        const Vec2 d1 = b - a;
        const Vec2 d2 = c - b;
        const double l1 = norm(d1), l2 = norm(d2);
        if (l2 < 1e-3) continue;
        const double cross = std::abs(d1.x * d2.y - d1.y * d2.x);
        const double dot = d1.x * d2.x + d1.y * d2.y;
        if (cross <= 1e-3 * l1 * l2 && dot >= 0.0) continue;
        out.push_back(b);
    }
    if (norm(pts.back() - out.back()) >= 1e-3) out.push_back(pts.back());
    pts = std::move(out);
}

}  // namespace

raster::Islands raster::cpu_islands(int nx, int ny, std::span<const std::uint8_t> surviving) {
    if (nx <= 0 || ny <= 0 || nx > std::numeric_limits<int>::max() / ny ||
        surviving.size() != static_cast<std::size_t>(nx) * ny)
        throw std::invalid_argument("invalid flood fill dimensions");
    ZoneRaster zr;
    zr.pg.nx = nx;
    zr.pg.ny = ny;
    zr.surviving.assign(surviving.begin(), surviving.end());
    flood_fill_zone_raster(zr);
    return {std::move(zr.comp_id), std::move(zr.island_cells), zr.main_island, zr.surviving_count};
}

PowerPlaneVerifyStats verify_and_stitch_power_planes(const Board& board, const RouterOptions& opt_with_margin,
                                                     const RouterOptions& raw_opt, RouteResult& res,
                                                     PowerPlanePlanReport& report,
                                                     const PowerPlaneVerifyContext& ctx) {
    PowerPlaneVerifyStats stats;
    if (report.zones.empty() || board.layers.empty()) return stats;

    auto stopped = [&]() -> bool {
        if (stats.stopped_early) return true;
        if (ctx.should_stop && ctx.should_stop()) {
            stats.stopped_early = true;
            return true;
        }
        return false;
    };
    (void)stopped();

    const int nl = static_cast<int>(board.layers.size());
    std::unique_ptr<detail::StaticChecker> statics;
    auto ensure_statics = [&]() -> const detail::StaticChecker& {
        if (!statics) statics = std::make_unique<detail::StaticChecker>(board, opt_with_margin);
        return *statics;
    };

    struct EffectiveVia {
        int padstack = -1;
        Vec2 pos{};
        double diameter = 0.0;
        double drill = 0.0;
        LayerSpan span{-1, -1};
    };

    auto make_effective_routed_via = [&](const RoutedVia& rv, EffectiveVia& out_ev) -> bool {
        if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= board.vias.size()) return false;
        const ViaPadstack& vps = board.vias[static_cast<std::size_t>(rv.padstack)];
        out_ev = {rv.padstack, rv.pos, vps.diameter, vps.drill, effective_via_span(board, vps)};
        return true;
    };

    auto make_effective_fixed_via = [&](const FixedVia& fv, EffectiveVia& out_ev) -> bool {
        const bool known = fv.padstack >= 0 && static_cast<std::size_t>(fv.padstack) < board.vias.size();
        const double dia = known ? board.vias[static_cast<std::size_t>(fv.padstack)].diameter : 0.0;
        const double drl = known ? board.vias[static_cast<std::size_t>(fv.padstack)].drill : 0.0;
        const bool has_override = (fv.layer_from >= 0 || fv.layer_to >= 0);
        const LayerSpan sp = has_override
                                 ? resolve_via_span(board, fv)
                                 : (known ? effective_via_span(board, board.vias[static_cast<std::size_t>(fv.padstack)])
                                          : LayerSpan{0, std::max(0, nl - 1)});
        out_ev = {fv.padstack, fv.pos, dia, drl, sp};
        return true;
    };

    auto inside_inset_poly = [](Vec2 pt, const std::vector<Vec2>& poly, double inset) -> bool {
        if (poly.size() < 3 || !point_in_polygon(pt, poly)) return false;
        return dist_point_polyline_closed(pt, poly) >= inset;
    };

    auto via_pos_legal = [&](int net, int via_ps, Vec2 pos, bool allow_same_net_smd = false) -> bool {
        if (via_ps < 0 || static_cast<std::size_t>(via_ps) >= board.vias.size()) return false;
        const ViaPadstack& ps = board.vias[static_cast<std::size_t>(via_ps)];
        const double vr = 0.5 * ps.diameter;
        const double dr = ps.drill;
        const Shape vshape = Shape::circle(pos, vr);

        if (!ensure_statics().clear(net, -1, true, vshape, dr)) return false;

        // Avoid drilling a bridge via into pad copper (except same-net single-layer SMD thermal
        // pads as a last-resort fallback when an island cannot otherwise be stitched).
        for (const Pad& pad : board.pads) {
            if (allow_same_net_smd && pad.net == net && !pad.copper.empty()) {
                bool single_outer = true;
                int sole_l = -2;
                for (const auto& cs : pad.copper) {
                    if (cs.layer < 0) {
                        single_outer = false;
                        break;
                    }
                    if (sole_l == -2) sole_l = cs.layer;
                    else if (sole_l != cs.layer) {
                        single_outer = false;
                        break;
                    }
                }
                if (single_outer && (sole_l == 0 || sole_l == nl - 1)) continue;
            }
            for (const auto& cs : pad.copper) {
                if (dist_shape_shape(vshape, cs.shape) <= 1.0) return false;
            }
        }

        const double ca = detail::net_clearance(board, net, opt_with_margin);
        for (std::size_t oi = 0; oi < res.nets.size() && oi < board.nets.size(); ++oi) {
            const NetRoute& onr = res.nets[oi];
            const bool same = (static_cast<int>(oi) == net);
            const double co = detail::net_clearance(board, static_cast<int>(oi), opt_with_margin);
            const double need_cu = std::max(ca, co) + 1.0;

            for (const RoutedVia& ov : onr.vias) {
                const bool known = ov.padstack >= 0 && static_cast<std::size_t>(ov.padstack) < board.vias.size();
                const double ov_r = known ? 0.5 * board.vias[static_cast<std::size_t>(ov.padstack)].diameter : 0.0;
                const double ov_dr = known ? board.vias[static_cast<std::size_t>(ov.padstack)].drill : 0.0;
                const double center_d = norm(pos - ov.pos);
                if (dr > 0.0 && ov_dr > 0.0 &&
                    center_d < 0.5 * (dr + ov_dr) + opt_with_margin.hole_gap(same) + 1.0)
                    return false;
                if (same) {
                    if (center_d < vr + ov_r + 1.0) return false;
                } else {
                    if (center_d < vr + ov_r + need_cu) return false;
                    if (dr > 0.0 && center_d - ov_r < 0.5 * dr + opt_with_margin.hole_clearance_um + 1.0) return false;
                    if (ov_dr > 0.0 && center_d - vr < 0.5 * ov_dr + opt_with_margin.hole_clearance_um + 1.0)
                        return false;
                }
            }
            if (same) continue;
            for (const RoutedWire& ow : onr.wires) {
                for (std::size_t k = 0; k + 1 < ow.pts.size(); ++k) {
                    const Shape seg = Shape::capsule(ow.pts[k], ow.pts[k + 1], 0.5 * ow.width);
                    if (dist_shape_shape(vshape, seg) < need_cu) return false;
                    if (dr > 0.0 && dist_point_shape(pos, seg) < 0.5 * dr + opt_with_margin.hole_clearance_um + 1.0)
                        return false;
                }
            }
        }
        return true;
    };

    struct ForeignSeg {
        Vec2 a, b;
        double half_w = 0.0;
        double need_cu = 0.0;
        Box bb;
    };
    struct ForeignVia {
        Vec2 pos;
        double r = 0.0;
        double dr = 0.0;
        double need_cu = 0.0;
    };

    auto build_foreign_layer_cache = [&](int net, int layer, std::vector<ForeignSeg>& fsegs,
                                         std::vector<ForeignVia>& fvias) {
        fsegs.clear();
        fvias.clear();
        const double ca = detail::net_clearance(board, net, opt_with_margin);
        for (std::size_t oi = 0; oi < res.nets.size() && oi < board.nets.size(); ++oi) {
            if (static_cast<int>(oi) == net) continue;
            const NetRoute& onr = res.nets[oi];
            const double co = detail::net_clearance(board, static_cast<int>(oi), opt_with_margin);
            const double need_cu = std::max(ca, co) + 1.0;
            for (const RoutedWire& ow : onr.wires) {
                if (ow.layer != layer) continue;
                const double hw = 0.5 * ow.width;
                for (std::size_t k = 0; k + 1 < ow.pts.size(); ++k) {
                    Box bb;
                    bb.add(ow.pts[k]);
                    bb.add(ow.pts[k + 1]);
                    bb = bb.inflated(hw + need_cu);
                    fsegs.push_back({ow.pts[k], ow.pts[k + 1], hw, need_cu, bb});
                }
            }
            for (const RoutedVia& ov : onr.vias) {
                EffectiveVia ev;
                if (!make_effective_routed_via(ov, ev)) continue;
                if (!via_touches_layer(ev.span, layer)) continue;
                fvias.push_back({ev.pos, 0.5 * ev.diameter, ev.drill, need_cu});
            }
            for (std::size_t fi = 0; fi < board.fixed_vias.size(); ++fi) {
                const FixedVia& fv = board.fixed_vias[fi];
                if (fv.net != static_cast<int>(oi)) continue;
                if (fi < res.fixed_via_removed.size() && res.fixed_via_removed[fi]) continue;
                EffectiveVia ev;
                make_effective_fixed_via(fv, ev);
                if (ev.diameter <= 0.0 || !via_touches_layer(ev.span, layer)) continue;
                fvias.push_back({ev.pos, 0.5 * ev.diameter, ev.drill, need_cu});
            }
        }
    };

    auto seg_legal_cached = [&](int net, int layer, Vec2 a, Vec2 b, double width,
                                const std::vector<ForeignSeg>& fsegs,
                                const std::vector<ForeignVia>& fvias) -> bool {
        if (layer < 0 || layer >= nl) return false;
        const double hw = 0.5 * width;
        const Shape seg = Shape::capsule(a, b, hw);
        if (!ensure_statics().clear(net, layer, false, seg, 0.0)) return false;
        Box sbb;
        sbb.add(a);
        sbb.add(b);
        sbb = sbb.inflated(hw + 2.0);
        for (const ForeignSeg& fs : fsegs) {
            if (fs.bb.x1 < sbb.x0 || fs.bb.x0 > sbb.x1 || fs.bb.y1 < sbb.y0 || fs.bb.y0 > sbb.y1) continue;
            if (dist_segment_segment(a, b, fs.a, fs.b) < hw + fs.half_w + fs.need_cu) return false;
        }
        for (const ForeignVia& fv : fvias) {
            const double d = dist_point_segment(fv.pos, a, b);
            if (d < hw + fv.r + fv.need_cu) return false;
            if (fv.dr > 0.0 && d < hw + 0.5 * fv.dr + opt_with_margin.hole_clearance_um + 1.0) return false;
        }
        return true;
    };

    auto collect_surviving_wires = [&](int ni) -> std::vector<RoutedWire> {
        std::vector<RoutedWire> wires;
        if (ni < 0 || static_cast<std::size_t>(ni) >= res.nets.size()) return wires;
        const NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
        wires.insert(wires.end(), nr.wires.begin(), nr.wires.end());
        for (std::size_t fi = 0; fi < board.fixed_wires.size(); ++fi) {
            const FixedWire& fw = board.fixed_wires[fi];
            if (fw.net != ni) continue;
            if (fi < res.fixed_wire_removed.size() && res.fixed_wire_removed[fi]) continue;
            wires.push_back({fw.layer, fw.width, fw.pts});
        }
        for (const auto& [fi, kw] : res.fixed_wire_kept_parts) {
            (void)fi;
            if (kw.net == ni) wires.push_back({kw.layer, kw.width, kw.pts});
        }
        return wires;
    };

    auto collect_surviving_vias = [&](int ni) -> std::vector<EffectiveVia> {
        std::vector<EffectiveVia> vias;
        if (ni < 0 || static_cast<std::size_t>(ni) >= res.nets.size()) return vias;
        const NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
        for (const RoutedVia& rv : nr.vias) {
            EffectiveVia ev;
            if (make_effective_routed_via(rv, ev)) vias.push_back(ev);
        }
        for (std::size_t fi = 0; fi < board.fixed_vias.size(); ++fi) {
            const FixedVia& fv = board.fixed_vias[fi];
            if (fv.net != ni) continue;
            if (fi < res.fixed_via_removed.size() && res.fixed_via_removed[fi]) continue;
            EffectiveVia ev;
            make_effective_fixed_via(fv, ev);
            vias.push_back(ev);
        }
        return vias;
    };

    // Rasterize one planned zone subtracting all foreign copper, drills, keepouts, sibling zones,
    // and (for thermal-relief pads not in `solid_upgraded_pads`) thermal-relief moat rings.
    auto rasterize_zone = [&](std::size_t zi, ZoneRaster& zr, bool init_in_zone) {
        const PlannedPlaneZone& pz = report.zones[zi];
        const int ni = pz.net;
        const int layer = pz.layer;
        zr.zone_idx = zi;
        zr.layer = layer;

        if (init_in_zone) {
            Box zbb;
            for (const Vec2& p : pz.outline_dsn) zbb.add(p);
            zr.pg = make_raster_grid(zbb, 125.0, 95000);
            const std::size_t n = static_cast<std::size_t>(zr.pg.nx) * static_cast<std::size_t>(zr.pg.ny);
            zr.in_zone.assign(n, 0);
            zr.total_zone_cells = 0;

            Box rect;
            const bool is_rect = is_axis_aligned_rect(pz.outline_dsn, rect);
            const double edge_clr = std::max(raw_opt.edge_clearance_um, 150.0);
            const bool check_outline = !board.boundaries.empty();
            const bool check_cutouts = !board.cutouts.empty();
            raster::Mask outline;
            raster::Mask excluded;
            if (auto* audit = raw_opt.raster_audit) {
                const raster::Grid grid{zr.pg.nx, zr.pg.ny, zr.pg.cell_center(0, 0), zr.pg.cell_um};
                outline = is_rect
                    ? raster::mask(*audit, grid, Shape::rect(rect.x0, rect.y0, rect.x1, rect.y1), raster::Test::Closed)
                    : raster::mask(*audit, grid, Shape::polygon(pz.outline_dsn), raster::Test::Ring);
                excluded.resize(n);
                for (const Shape& cut : board.cutouts) {
                    const auto holes = raster::mask(*audit, grid, cut, raster::Test::Clearance, edge_clr);
                    for (std::size_t i = 0; i < n; ++i) excluded[i] |= holes[i];
                }
            }

            for (int gy = 0; gy < zr.pg.ny; ++gy) {
                for (int gx = 0; gx < zr.pg.nx; ++gx) {
                    const Vec2 c = zr.pg.cell_center(gx, gy);
                    bool inside = is_rect
                                      ? (c.x >= rect.x0 && c.x <= rect.x1 && c.y >= rect.y0 && c.y <= rect.y1)
                                      : point_in_polygon(c, pz.outline_dsn);
                    const auto cell = zr.pg.cidx(gx, gy);
                    if (!outline.empty()) inside = raster::checked(outline[cell] != 0, inside);
                    if (!inside) continue;
                    if (check_outline) {
                        if (!board.inside_outline(c) || board.dist_to_outline(c) < edge_clr) continue;
                    }
                    if (check_cutouts) {
                        bool in_cut = false;
                        for (const Shape& cut : board.cutouts) {
                            if (point_in_shape(c, cut) || dist_point_shape(c, cut) < edge_clr) {
                                in_cut = true;
                                break;
                            }
                        }
                        if (!excluded.empty()) in_cut = raster::checked(excluded[cell] != 0, in_cut);
                        if (in_cut) continue;
                    }
                    zr.in_zone[zr.pg.cidx(gx, gy)] = 1;
                    ++zr.total_zone_cells;
                }
            }
        }

        zr.surviving = zr.in_zone;
        const PlaneGrid& pg = zr.pg;
        const double half_min_w = 0.5 * std::max(100.0, pz.min_thickness_um);
        const double cell_pad = 0.5 * pg.cell_um;

        auto clear_box_iter = [&](const Box& bb, auto&& pred) {
            const int gx0 = std::max(0, static_cast<int>(std::floor((bb.x0 - pg.x0) / pg.cell_um)));
            const int gx1 = std::min(pg.nx - 1, static_cast<int>(std::floor((bb.x1 - pg.x0) / pg.cell_um)));
            const int gy0 = std::max(0, static_cast<int>(std::floor((bb.y0 - pg.y0) / pg.cell_um)));
            const int gy1 = std::min(pg.ny - 1, static_cast<int>(std::floor((bb.y1 - pg.y0) / pg.cell_um)));
            for (int gy = gy0; gy <= gy1; ++gy) {
                for (int gx = gx0; gx <= gx1; ++gx) {
                    const std::size_t ci = pg.cidx(gx, gy);
                    if (!zr.surviving[ci]) continue;
                    if (pred(pg.cell_center(gx, gy))) zr.surviving[ci] = 0;
                }
            }
        };

        auto clear_disk = [&](Vec2 pos, double r) {
            const double r2 = r * r;
            Box bb{pos.x - r, pos.y - r, pos.x + r, pos.y + r};
            clear_box_iter(bb, [&](Vec2 c) {
                const double dx = c.x - pos.x, dy = c.y - pos.y;
                return dx * dx + dy * dy <= r2;
            });
        };

        auto clear_segment = [&](Vec2 a, Vec2 b, double r) {
            const Box bb{std::min(a.x, b.x) - r, std::min(a.y, b.y) - r,
                         std::max(a.x, b.x) + r, std::max(a.y, b.y) + r};
            clear_box_iter(bb, [&](Vec2 c) { return dist_point_segment(c, a, b) <= r; });
        };

        auto clear_shape = [&](const Shape& sh, double inflate) {
            Box bb = sh.bbox().inflated(inflate);
            clear_box_iter(bb, [&](Vec2 c) { return dist_point_shape(c, sh) <= inflate; });
        };

        // 1. Foreign pads on this layer.
        for (const Pad& pad : board.pads) {
            if (pad.net == ni) continue;
            const double clr = std::max(pz.clearance_um, detail::net_clearance(board, pad.net, raw_opt));
            const double inf = clr + half_min_w + cell_pad;
            for (const auto& cs : pad.copper) {
                if (cs.layer != -1 && cs.layer != layer) continue;
                clear_shape(cs.shape, inf);
            }
        }

        // 2. Foreign pad clearances & drill holes.
        for (const PadClearance& pc : board.pad_clearances) {
            if (pc.net == ni) continue;
            const double clr = std::max({pz.clearance_um, pc.floor, detail::net_clearance(board, pc.net, raw_opt)});
            const double inf = clr + half_min_w + cell_pad;
            for (const auto& cs : pc.copper) {
                if (cs.layer != -1 && cs.layer != layer) continue;
                clear_shape(cs.shape, inf);
            }
            const double hinf =
                std::max({raw_opt.hole_clearance_um, pz.clearance_um, pc.floor}) + half_min_w + cell_pad;
            for (const Shape& h : pc.holes) {
                clear_shape(h, hinf);
            }
        }

        // 3. Foreign routed wires & vias (plus surviving fixed wires & vias).
        for (std::size_t oi = 0; oi < board.nets.size(); ++oi) {
            if (static_cast<int>(oi) == ni) continue;
            const double clr = std::max(pz.clearance_um, detail::net_clearance(board, static_cast<int>(oi), raw_opt));
            const std::vector<RoutedWire> owires = collect_surviving_wires(static_cast<int>(oi));
            for (const RoutedWire& ow : owires) {
                if (ow.layer != layer) continue;
                const double rad = 0.5 * ow.width + clr + half_min_w + cell_pad;
                for (std::size_t k = 0; k + 1 < ow.pts.size(); ++k) {
                    clear_segment(ow.pts[k], ow.pts[k + 1], rad);
                }
            }
            const std::vector<EffectiveVia> ovias = collect_surviving_vias(static_cast<int>(oi));
            for (const EffectiveVia& ov : ovias) {
                if (ov.diameter <= 0.0 || !via_touches_layer(ov.span, layer)) continue;
                const double vr = 0.5 * ov.diameter + clr;
                const double hr =
                    ov.drill > 0.0 ? (0.5 * ov.drill + std::max(raw_opt.hole_clearance_um, pz.clearance_um)) : 0.0;
                clear_disk(ov.pos, std::max(vr, hr) + half_min_w + cell_pad);
            }
        }

        // 4. Hard board keepouts (Kind::All, foreign net), DRU pour restrictions, and sibling planned zones on this layer.
        for (const Keepout& ko : board.keepouts) {
            if (ko.kind != Keepout::Kind::All) continue;
            if (ko.allowed_net == ni) continue;
            if (ko.layer >= 0 && ko.layer != layer) continue;
            clear_shape(ko.shape, pz.clearance_um + half_min_w + cell_pad);
        }
        if (opt_with_margin.dru_engine && layer >= 0 && layer < nl) {
            int dl = opt_with_margin.dru_engine->layer_index(board.layers[static_cast<std::size_t>(layer)].name);
            if (dl < 0 && nl == opt_with_margin.dru_engine->num_layers()) dl = layer;
            if (dl >= 0 && opt_with_margin.dru_engine->has_pour_restrictions(dl)) {
                const int dn = (ni >= 0 && static_cast<std::size_t>(ni) < board.nets.size())
                                   ? opt_with_margin.dru_engine->net_index(board.nets[static_cast<std::size_t>(ni)].name)
                                   : -1;
                const double req = pz.clearance_um + half_min_w + cell_pad;
                for (int y = 0; y < pg.ny; ++y) {
                    for (int x = 0; x < pg.nx; ++x) {
                        const std::size_t ci = pg.cidx(x, y);
                        if (!zr.surviving[ci]) continue;
                        const Vec2 c = pg.cell_center(x, y);
                        if (opt_with_margin.dru_engine->is_pour_blocked_at({c.x, -c.y}, req, dl, dn)) {
                            zr.surviving[ci] = 0;
                        }
                    }
                }
            }
        }
        for (std::size_t ozi = 0; ozi < report.zones.size(); ++ozi) {
            if (ozi == zi) continue;
            const PlannedPlaneZone& oz = report.zones[ozi];
            if (oz.layer != layer || oz.net == ni || oz.outline_dsn.size() < 3) continue;
            const double clr = std::max(pz.clearance_um, oz.clearance_um);
            clear_shape(Shape::polygon(oz.outline_dsn), clr + half_min_w + cell_pad);
        }

        // 5. Thermal-relief moat carving around same-net pads when zone uses thermal relief
        //    (or thru_hole_only, where SMD pads connect solid and PTH pads use thermal spokes).
        auto pad_is_thru_hole = [](const Pad& p) {
            return !p.copper.empty() && std::any_of(p.copper.begin(), p.copper.end(), [&](const auto& cs) {
                return cs.layer == -1 || cs.layer != p.copper.front().layer;
            });
        };
        if (pz.connect_pads_mode != "yes") {
            const double base_tgap = std::max(pz.thermal_gap_um, 150.0);
            const double base_spoke_hw = 0.5 * std::max(pz.thermal_bridge_width_um, 150.0) + 0.25 * pg.cell_um;
            const Net& bn = board.nets[static_cast<std::size_t>(ni)];
            for (int pi : bn.pads) {
                if (zr.solid_upgraded_pads.count(pi)) continue;
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                if (pz.connect_pads_mode == "thru_hole_only" && !pad_is_thru_hole(pad)) continue;
                double tgap = base_tgap;
                double spoke_hw = base_spoke_hw;
                if (const auto rit = zr.relaxed_pad_thermals.find(pi); rit != zr.relaxed_pad_thermals.end()) {
                    tgap = std::max(125.0, rit->second.first);
                    spoke_hw = 0.5 * std::max(150.0, rit->second.second) + 0.25 * pg.cell_um;
                }
                if (board.pad_place(pad) != PadPlace::OnBoard) continue;
                Box pbb;
                std::vector<const Shape*> lshapes;
                for (const auto& cs : pad.copper) {
                    if (cs.layer == -1 || cs.layer == layer) {
                        pbb.add(cs.shape.bbox());
                        lshapes.push_back(&cs.shape);
                    }
                }
                if (pbb.empty()) continue;
                const Vec2 pc{0.5 * (pbb.x0 + pbb.x1), 0.5 * (pbb.y0 + pbb.y1)};
                const Box moat_bb = pbb.inflated(tgap + cell_pad);
                clear_box_iter(moat_bb, [&](Vec2 c) {
                    double d = std::numeric_limits<double>::infinity();
                    for (const Shape* sh : lshapes) d = std::min(d, dist_point_shape(c, *sh));
                    if (d >= tgap) return false;
                    // In KiCad, thermal-relief pads cut out the zone polygon inside the pad itself
                    // (d <= 0) as well as the diagonal moat quadrants; only the 4 cardinal spoke
                    // corridors outside the pad remain zone copper.
                    if (d <= 0.0) return true;
                    const bool in_h_spoke = std::abs(c.y - pc.y) <= spoke_hw;
                    const bool in_v_spoke = std::abs(c.x - pc.x) <= spoke_hw;
                    return !(in_h_spoke || in_v_spoke);
                });
            }
        }

        flood_fill_zone_raster(zr);
        if (auto* audit = raw_opt.raster_audit) {
            auto labels = raster::islands(*audit, pg.nx, pg.ny, zr.surviving);
            labels.check(zr.comp_id, zr.island_cells, zr.main_island, zr.surviving_count);
            zr.comp_id = std::move(labels.ids);
        }
    };

    // Group zones by net index (deterministic order).
    std::map<int, std::vector<std::size_t>> zones_by_net;
    for (std::size_t zi = 0; zi < report.zones.size(); ++zi) {
        const auto& pz = report.zones[zi];
        if (!pz.family_id.empty()) continue;
        if (pz.net < 0 || static_cast<std::size_t>(pz.net) >= board.nets.size()) continue;
        if (pz.layer < 0 || pz.layer >= nl || pz.outline_dsn.size() < 3) continue;
        zones_by_net[pz.net].push_back(zi);
    }

    // Track layers with a Whole inner plane WireKeepout so bridge tracks avoid them.
    std::vector<uint8_t> whole_inner_layer(static_cast<std::size_t>(nl), 0);
    for (const auto& pz : report.zones) {
        if (pz.layer > 0 && pz.layer < nl - 1 && pz.topology == PlaneTopology::Whole) {
            whole_inner_layer[static_cast<std::size_t>(pz.layer)] = 1;
        }
    }

    std::set<std::pair<std::string, std::string>> recorded_solid_overrides;
    std::set<std::pair<std::string, std::string>> recorded_thermal_overrides;

    for (const auto& [ni, zidxs] : zones_by_net) {
        if (!ctx.net_selected.empty() &&
            (static_cast<std::size_t>(ni) >= ctx.net_selected.size() ||
             ctx.net_selected[static_cast<std::size_t>(ni)] == 0)) {
            continue;
        }
        const Net& bn = board.nets[static_cast<std::size_t>(ni)];
        std::vector<ZoneRaster> rasters(zidxs.size());
        for (std::size_t r = 0; r < zidxs.size(); ++r) {
            rasterize_zone(zidxs[r], rasters[r], /*init_in_zone=*/true);
            PlannedPlaneZone& pz = report.zones[zidxs[r]];
            pz.surviving_coverage =
                rasters[r].total_zone_cells > 0
                    ? static_cast<double>(rasters[r].surviving_count) / static_cast<double>(rasters[r].total_zone_cells)
                    : 0.0;
        }

        // P1-4: Starved-thermal spoke audit on every thermal-mode zone.
        // Detect any direct pad inside a thermal zone that has < 2 valid cardinal spokes reaching
        // the main connected zone body (e.g. J3 pad 35 on pico-ice pin-header rows) and upgrade it
        // to solid connect (emitted as `(zone_connect 2)` in native .kicad_pcb).
        static constexpr std::array<Vec2, 4> kCardDirs = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
        for (std::size_t r = 0; r < zidxs.size(); ++r) {
            PlannedPlaneZone& pz = report.zones[zidxs[r]];
            if (pz.connect_pads_mode == "yes") continue;
            ZoneRaster& zr = rasters[r];
            const PlaneGrid& pg = zr.pg;
            const double spoke_w = std::max(150.0, pz.thermal_bridge_width_um);
            const double spoke_gap = std::max(150.0, pz.thermal_gap_um);
            const double cell_area_mm2 = (pg.cell_um * pg.cell_um) * 1e-6;

            std::vector<ForeignSeg> layer_fsegs;
            std::vector<ForeignVia> layer_fvias;
            build_foreign_layer_cache(ni, pz.layer, layer_fsegs, layer_fvias);

            bool any_upgraded = false;
            auto is_th_pad = [](const Pad& p) {
                return !p.copper.empty() && std::any_of(p.copper.begin(), p.copper.end(), [&](const auto& cs) {
                    return cs.layer == -1 || cs.layer != p.copper.front().layer;
                });
            };
            for (int pi : bn.pads) {
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                if (pz.connect_pads_mode == "thru_hole_only" && !is_th_pad(pad)) continue;
                if (board.pad_place(pad) != PadPlace::OnBoard) continue;
                if (!point_in_polygon(pad.pos, pz.outline_dsn)) continue;
                Box pbb;
                for (const auto& cs : pad.copper) {
                    if (cs.layer == -1 || cs.layer == pz.layer) pbb.add(cs.shape.bbox());
                }
                if (pbb.empty()) continue;
                const double hx = 0.5 * (pbb.x1 - pbb.x0);
                const double hy = 0.5 * (pbb.y1 - pbb.y0);
                const Vec2 pc{0.5 * (pbb.x0 + pbb.x1), 0.5 * (pbb.y0 + pbb.y1)};

                auto eval_spokes = [&](const ZoneRaster& copper, double test_gap, double test_spoke_w,
                                       std::array<bool, 4>& out_ok, bool allow_moat_reach) -> int {
                    const int main_cells =
                        (copper.main_island >= 0 && static_cast<std::size_t>(copper.main_island) < copper.island_cells.size())
                            ? copper.island_cells[static_cast<std::size_t>(copper.main_island)]
                            : 0;
                    int main_hits = 0;
                    out_ok = {false, false, false, false};
                    for (std::size_t d_idx = 0; d_idx < kCardDirs.size(); ++d_idx) {
                        const Vec2& dir = kCardDirs[d_idx];
                        const double edge_r = (dir.x != 0.0) ? hx : hy;
                        const Vec2 p0{pc.x + dir.x * (edge_r + 0.25 * test_gap),
                                      pc.y + dir.y * (edge_r + 0.25 * test_gap)};
                        const Vec2 p1{pc.x + dir.x * (edge_r + test_gap + 0.5 * test_spoke_w),
                                      pc.y + dir.y * (edge_r + test_gap + 0.5 * test_spoke_w)};
                        if (!inside_inset_poly(p1, pz.outline_dsn, 0.25 * test_spoke_w)) continue;

                        const Shape probe = Shape::capsule(p0, p1, 0.5 * test_spoke_w);
                        bool blocked = false;
                        for (const Pad& op : board.pads) {
                            if (op.net == ni) continue;
                            const double clr = std::max(pz.clearance_um, detail::net_clearance(board, op.net, raw_opt));
                            for (const auto& ocs : op.copper) {
                                if (ocs.layer != -1 && ocs.layer != pz.layer) continue;
                                if (dist_shape_shape(probe, ocs.shape) < clr + 20.0) {
                                    blocked = true;
                                    break;
                                }
                            }
                            if (blocked) break;
                        }
                        if (!blocked) {
                            for (const PadClearance& opc : board.pad_clearances) {
                                if (opc.net == ni) continue;
                                const double hclr = std::max({raw_opt.hole_clearance_um, pz.clearance_um, opc.floor});
                                for (const Shape& h : opc.holes) {
                                    if (dist_shape_shape(probe, h) < hclr + 20.0) {
                                        blocked = true;
                                        break;
                                    }
                                }
                                if (blocked) break;
                            }
                        }
                        if (!blocked) {
                            for (const ForeignSeg& fs : layer_fsegs) {
                                if (dist_segment_segment(p0, p1, fs.a, fs.b) <
                                    0.5 * test_spoke_w + fs.half_w + pz.clearance_um + 20.0) {
                                    blocked = true;
                                    break;
                                }
                            }
                        }
                        if (!blocked) {
                            for (const ForeignVia& fv : layer_fvias) {
                                const double d = dist_point_segment(fv.pos, p0, p1);
                                if (d < 0.5 * test_spoke_w + fv.r + pz.clearance_um + 20.0) {
                                    blocked = true;
                                    break;
                                }
                                if (fv.dr > 0.0 &&
                                    d < 0.5 * test_spoke_w + 0.5 * fv.dr +
                                            std::max(raw_opt.hole_clearance_um, pz.clearance_um) + 20.0) {
                                    blocked = true;
                                    break;
                                }
                            }
                        }
                        if (blocked) continue;
                        out_ok[d_idx] = true;

                        // Check spoke tip lands in a surviving cell on the main connected zone body.
                        // When testing a relaxed smaller gap on an already-carved raster, also check
                        // outward to the baseline moat rim so cells cleared only by the wider base
                        // gap do not mask a valid relaxed spoke.
                        const double reach_end = allow_moat_reach
                                                     ? std::max(edge_r + test_gap + 0.5 * test_spoke_w,
                                                                edge_r + spoke_gap + 1.25 * pg.cell_um)
                                                     : (edge_r + test_gap + 0.5 * test_spoke_w);
                        const double reach_start = edge_r + test_gap + 0.5 * test_spoke_w;
                        const int n_chk = allow_moat_reach
                                              ? std::max(1, static_cast<int>(std::ceil((reach_end - reach_start) / (0.5 * pg.cell_um))))
                                              : 0;
                        bool hits_main = false;
                        for (int s = 0; s <= n_chk && !hits_main; ++s) {
                            const double dist = reach_start + (n_chk > 0 ? (reach_end - reach_start) * (static_cast<double>(s) / n_chk) : 0.0);
                            const Vec2 tp{pc.x + dir.x * dist, pc.y + dir.y * dist};
                            const int gx = static_cast<int>(std::floor((tp.x - pg.x0) / pg.cell_um));
                            const int gy = static_cast<int>(std::floor((tp.y - pg.y0) / pg.cell_um));
                            if (gx >= 0 && gx < pg.nx && gy >= 0 && gy < pg.ny) {
                                const int cid = copper.comp_id[pg.cidx(gx, gy)];
                                if (cid >= 0) {
                                    const int ic = copper.island_cells[static_cast<std::size_t>(cid)];
                                    const double i_area = static_cast<double>(ic) * cell_area_mm2;
                                    if (cid == copper.main_island || (main_cells > 0 && ic * 4 >= main_cells) ||
                                        (main_cells == 0 && i_area >= 1.5)) {
                                        hits_main = true;
                                    }
                                }
                            }
                        }
                        if (hits_main) ++main_hits;
                    }
                    return main_hits;
                };

                std::array<bool, 4> spoke_ok = {false, false, false, false};
                const int valid_main_spokes = eval_spokes(zr, spoke_gap, spoke_w, spoke_ok, /*allow_moat_reach=*/false);
                zr.valid_pad_spokes[pi] = spoke_ok;

                if (valid_main_spokes < 2) {
                    ++pz.starved_thermals_detected;
                    ++report.starved_thermals_detected;

                    // Bounded outer-layer starved-thermal local clearance relaxation before solid fallback.
                    bool relaxed_ok = false;
                    const bool is_outer_zone = (pz.layer == 0 || pz.layer == nl - 1);
                    if (is_outer_zone) {
                        const double min_safe_gap = std::max(125.0, std::min(spoke_gap, pz.min_thickness_um));
                        const double min_safe_spoke = std::max(150.0, std::min(spoke_w, pz.min_thickness_um));
                        // First try a smaller gap at full spoke width if the user requests it.
                        // Keep the clearance to other nets and the hole clearance in each test.
                        static constexpr std::array<std::pair<double, double>, 4> kRelaxLadder = {{
                            {0.80, 1.00},
                            {0.65, 1.00},
                            {0.80, 0.80},
                            {0.65, 0.65},
                        }};
                        const ReconciledNetDemands rd_pad =
                            raw_opt.net_currents.empty() ? ReconciledNetDemands{}
                                                         : reconcile_net_current_demands(board, ni, raw_opt);
                        for (const auto& [fg, fw] : kRelaxLadder) {
                            if (fw == 1.0 && !raw_opt.relax_thermal_gap) continue;
                            const double cand_gap = std::max(min_safe_gap, spoke_gap * fg);
                            const double cand_spoke = std::max(min_safe_spoke, spoke_w * fw);
                            if (cand_gap >= spoke_gap - 1.0 && cand_spoke >= spoke_w - 1.0) continue;
                            std::array<bool, 4> r_ok = {false, false, false, false};
                            // The original gap can isolate a spoke. Check the copper that the
                            // smaller gap restores before we accept the full width.
                            std::optional<ZoneRaster> trial;
                            if (fw == 1.0) {
                                trial = zr;
                                trial->relaxed_pad_thermals[pi] = {cand_gap, cand_spoke};
                                rasterize_zone(zidxs[r], *trial, false);
                            }
                            const int r_spokes = eval_spokes(trial ? *trial : zr, cand_gap, cand_spoke,
                                                             r_ok, !trial);
                            if (r_spokes < 2) continue;

                            // Ensure relaxed spokes still satisfy any declared pad current demand.
                            bool amp_ok = true;
                            for (const auto& [dpi, dlist] : rd_pad.pad_demands) {
                                if (dpi != pi) continue;
                                for (const auto& dem : dlist) {
                                    CurrentSizingConfig scfg;
                                    scfg.delta_t_c = dem.temp_rise_c;
                                    scfg.ambient_temp_c = dem.ambient_temp_c;
                                    const SpokeGroupCapacityResult cap = spoke_group_capacity_a(
                                        r_spokes, cand_spoke, pz.copper_thickness_um, true, scfg);
                                    if (!cap.resolved || cap.conservative_capacity_a + 1e-6 < dem.current_a) {
                                        amp_ok = false;
                                        break;
                                    }
                                }
                                if (!amp_ok) break;
                            }
                            if (!amp_ok) continue;

                            zr.relaxed_pad_thermals[pi] = {cand_gap, cand_spoke};
                            zr.valid_pad_spokes[pi] = r_ok;
                            any_upgraded = true;
                            relaxed_ok = true;
                            if (recorded_thermal_overrides.insert({pad.ref, pad.pin}).second) {
                                report.thermal_pad_overrides.push_back(
                                    {pad.ref, pad.pin, pz.net_name, pz.layer_name,
                                     cand_gap, cand_spoke, valid_main_spokes, r_spokes, pad.pos});
                                ++pz.starved_thermals_relaxed;
                                ++report.starved_thermals_relaxed;
                            }
                            break;
                        }
                    }

                    if (!relaxed_ok) {
                        zr.solid_upgraded_pads.insert(pi);
                        any_upgraded = true;
                        if (recorded_solid_overrides.insert({pad.ref, pad.pin}).second) {
                            report.solid_pad_overrides.push_back(
                                {pad.ref, pad.pin, pz.net_name, pz.layer_name, valid_main_spokes, pad.pos});
                            ++pz.starved_thermals_upgraded;
                            ++report.starved_thermals_upgraded;
                        }
                    }
                }
            }

            if (any_upgraded) {
                rasterize_zone(zidxs[r], zr, /*init_in_zone=*/false);
                pz.surviving_coverage =
                    zr.total_zone_cells > 0
                        ? static_cast<double>(zr.surviving_count) / static_cast<double>(zr.total_zone_cells)
                        : 0.0;
            }
        }

        // Collect on-board pads for net `ni`.
        std::vector<int> on_board_pads;
        for (int pi : bn.pads) {
            if (board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                on_board_pads.push_back(pi);
            }
        }
        if (on_board_pads.size() < 2) continue;

        // Build global multi-layer DSU combining on-board pads, surviving wires, surviving vias,
        // and surviving pour islands across all zones of net `ni`.
        struct NetConnectivity {
            std::vector<RoutedWire> wires;
            std::vector<EffectiveVia> vias;
            std::vector<int> parent;
            std::vector<std::size_t> zone_isl_off;
            std::size_t wire_off = 0;
            std::size_t via_off = 0;
            std::size_t isl_off = 0;
            std::size_t total_nodes = 0;

            int uf_find(int x) {
                while (parent[static_cast<std::size_t>(x)] != x) {
                    parent[static_cast<std::size_t>(x)] =
                        parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
                    x = parent[static_cast<std::size_t>(x)];
                }
                return x;
            }
            void uf_union(int a, int b) {
                a = uf_find(a);
                b = uf_find(b);
                if (a != b) parent[static_cast<std::size_t>(b)] = a;
            }
        };

        auto build_connectivity = [&]() -> NetConnectivity {
            NetConnectivity nc;
            nc.wires = collect_surviving_wires(ni);
            nc.vias = collect_surviving_vias(ni);
            nc.wire_off = on_board_pads.size();
            nc.via_off = nc.wire_off + nc.wires.size();
            nc.isl_off = nc.via_off + nc.vias.size();
            nc.zone_isl_off.resize(rasters.size(), 0);
            std::size_t cur = nc.isl_off;
            for (std::size_t r = 0; r < rasters.size(); ++r) {
                nc.zone_isl_off[r] = cur;
                cur += rasters[r].island_cells.size();
            }
            nc.total_nodes = cur;
            nc.parent.resize(nc.total_nodes);
            std::iota(nc.parent.begin(), nc.parent.end(), 0);

            // 1. Pad <-> Pad, Pad <-> Wire, Pad <-> Via, Wire <-> Wire, Wire <-> Via, Via <-> Via
            struct LayerShape {
                Shape sh;
                Box bb;
                int node = -1;
            };
            for (int l = 0; l < nl; ++l) {
                std::vector<LayerShape> litems;
                for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                    const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[pki])];
                    for (const auto& cs : pad.copper) {
                        if (cs.layer == -1 || cs.layer == l) {
                            litems.push_back({cs.shape, cs.shape.bbox(), static_cast<int>(pki)});
                        }
                    }
                }
                for (std::size_t wi = 0; wi < nc.wires.size(); ++wi) {
                    const RoutedWire& w = nc.wires[wi];
                    if (w.layer != l) continue;
                    const double hw = 0.5 * std::max(w.width, 1.0);
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                        Shape s = Shape::capsule(w.pts[k], w.pts[k + 1], hw);
                        litems.push_back({s, s.bbox(), static_cast<int>(nc.wire_off + wi)});
                    }
                }
                for (std::size_t vi = 0; vi < nc.vias.size(); ++vi) {
                    const EffectiveVia& ev = nc.vias[vi];
                    if (ev.diameter <= 0.0 || !via_touches_layer(ev.span, l)) continue;
                    Shape s = Shape::circle(ev.pos, 0.5 * std::max(ev.diameter, 1.0));
                    litems.push_back({s, s.bbox(), static_cast<int>(nc.via_off + vi)});
                }
                for (std::size_t i = 0; i < litems.size(); ++i) {
                    for (std::size_t j = i + 1; j < litems.size(); ++j) {
                        if (nc.uf_find(litems[i].node) == nc.uf_find(litems[j].node)) continue;
                        if (litems[i].bb.x1 + 2.0 < litems[j].bb.x0 || litems[j].bb.x1 + 2.0 < litems[i].bb.x0 ||
                            litems[i].bb.y1 + 2.0 < litems[j].bb.y0 || litems[j].bb.y1 + 2.0 < litems[i].bb.y0) {
                            continue;
                        }
                        if (dist_shape_shape(litems[i].sh, litems[j].sh) <= 2.0) {
                            nc.uf_union(litems[i].node, litems[j].node);
                        }
                    }
                }
            }

            // 2. Link vias, wires, and pads to surviving pour islands on each zone.
            for (std::size_t r = 0; r < rasters.size(); ++r) {
                const ZoneRaster& zr = rasters[r];
                const PlannedPlaneZone& pz = report.zones[zidxs[r]];
                const PlaneGrid& pg = zr.pg;
                const std::size_t ioff = nc.zone_isl_off[r];
                if (zr.island_cells.empty()) continue;

                auto link_pt_radius = [&](Vec2 pos, double rad, int node) {
                    const double half_c = 0.5 * pg.cell_um;
                    const double qrad = rad + half_c;
                    const double rad2 = rad * rad;
                    const int gx0 = std::max(0, static_cast<int>(std::floor((pos.x - qrad - pg.x0) / pg.cell_um)));
                    const int gx1 = std::min(pg.nx - 1, static_cast<int>(std::floor((pos.x + qrad - pg.x0) / pg.cell_um)));
                    const int gy0 = std::max(0, static_cast<int>(std::floor((pos.y - qrad - pg.y0) / pg.cell_um)));
                    const int gy1 = std::min(pg.ny - 1, static_cast<int>(std::floor((pos.y + qrad - pg.y0) / pg.cell_um)));
                    for (int gy = gy0; gy <= gy1; ++gy) {
                        for (int gx = gx0; gx <= gx1; ++gx) {
                            const int cid = zr.comp_id[pg.cidx(gx, gy)];
                            if (cid < 0) continue;
                            // Exact circle-to-cell-square intersection (Thread #5): never union
                            // bbox corners that lie outside the actual copper disk.
                            const Vec2 cc = pg.cell_center(gx, gy);
                            const double dx = std::max(0.0, std::abs(pos.x - cc.x) - half_c);
                            const double dy = std::max(0.0, std::abs(pos.y - cc.y) - half_c);
                            if (dx * dx + dy * dy <= rad2 + 1e-6) {
                                nc.uf_union(node, static_cast<int>(ioff + static_cast<std::size_t>(cid)));
                            }
                        }
                    }
                };

                // Vias connect solid to zones they span.
                for (std::size_t vi = 0; vi < nc.vias.size(); ++vi) {
                    const EffectiveVia& ev = nc.vias[vi];
                    if (ev.diameter <= 0.0 || !via_touches_layer(ev.span, zr.layer)) continue;
                    link_pt_radius(ev.pos, 0.5 * ev.diameter, static_cast<int>(nc.via_off + vi));
                }

                // Wires on zone layer connect directly to surviving islands they touch.
                for (std::size_t wi = 0; wi < nc.wires.size(); ++wi) {
                    const RoutedWire& w = nc.wires[wi];
                    if (w.layer != zr.layer) continue;
                    const double hw = 0.5 * w.width;
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                        const double len = norm(w.pts[k + 1] - w.pts[k]);
                        const int steps = std::max(1, static_cast<int>(std::ceil(len / (0.5 * pg.cell_um))));
                        for (int s = 0; s <= steps; ++s) {
                            const double t = static_cast<double>(s) / static_cast<double>(steps);
                            const Vec2 pt{w.pts[k].x + t * (w.pts[k + 1].x - w.pts[k].x),
                                          w.pts[k].y + t * (w.pts[k + 1].y - w.pts[k].y)};
                            link_pt_radius(pt, hw, static_cast<int>(nc.wire_off + wi));
                        }
                    }
                }

                // Pads on zone layer connect either solid or via genuinely surviving cardinal spokes.
                const double spoke_w = std::max(150.0, pz.thermal_bridge_width_um);
                const double spoke_gap = std::max(150.0, pz.thermal_gap_um);
                for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                    const int pi = on_board_pads[pki];
                    const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                    if (!point_in_polygon(pad.pos, pz.outline_dsn)) continue;
                    Box pbb;
                    std::vector<const Shape*> lshapes;
                    for (const auto& cs : pad.copper) {
                        if (cs.layer == -1 || cs.layer == zr.layer) {
                            pbb.add(cs.shape.bbox());
                            lshapes.push_back(&cs.shape);
                        }
                    }
                    if (pbb.empty()) continue;
                    auto is_th_pad_conn = [](const Pad& p) {
                        return !p.copper.empty() && std::any_of(p.copper.begin(), p.copper.end(), [&](const auto& cs) {
                            return cs.layer == -1 || cs.layer != p.copper.front().layer;
                        });
                    };
                    const bool is_solid = (pz.connect_pads_mode == "yes") ||
                                          (pz.connect_pads_mode == "thru_hole_only" && !is_th_pad_conn(pad)) ||
                                          (zr.solid_upgraded_pads.count(pi) != 0);
                    if (is_solid) {
                        const double half_c = 0.5 * pg.cell_um;
                        const Box qbb = pbb.inflated(half_c);
                        const int gx0 = std::max(0, static_cast<int>(std::floor((qbb.x0 - pg.x0) / pg.cell_um)));
                        const int gx1 = std::min(pg.nx - 1, static_cast<int>(std::floor((qbb.x1 - pg.x0) / pg.cell_um)));
                        const int gy0 = std::max(0, static_cast<int>(std::floor((qbb.y0 - pg.y0) / pg.cell_um)));
                        const int gy1 = std::min(pg.ny - 1, static_cast<int>(std::floor((qbb.y1 - pg.y0) / pg.cell_um)));
                        for (int gy = gy0; gy <= gy1; ++gy) {
                            for (int gx = gx0; gx <= gx1; ++gx) {
                                const int cid = zr.comp_id[pg.cidx(gx, gy)];
                                if (cid < 0) continue;
                                // Require actual pad-copper intersection with the cell (Thread #5).
                                const Vec2 cc = pg.cell_center(gx, gy);
                                bool touches = false;
                                for (const Shape* sh : lshapes) {
                                    if (dist_point_shape(cc, *sh) <= half_c + 1e-6) {
                                        touches = true;
                                        break;
                                    }
                                }
                                if (touches) {
                                    nc.uf_union(static_cast<int>(pki),
                                                static_cast<int>(ioff + static_cast<std::size_t>(cid)));
                                }
                            }
                        }
                    } else {
                        const double hx = 0.5 * (pbb.x1 - pbb.x0);
                        const double hy = 0.5 * (pbb.y1 - pbb.y0);
                        const Vec2 pc{0.5 * (pbb.x0 + pbb.x1), 0.5 * (pbb.y0 + pbb.y1)};
                        const auto sp_it = zr.valid_pad_spokes.find(pi);
                        double pad_spoke_gap = spoke_gap;
                        double pad_spoke_w = spoke_w;
                        if (const auto rit = zr.relaxed_pad_thermals.find(pi); rit != zr.relaxed_pad_thermals.end()) {
                            pad_spoke_gap = std::max(125.0, rit->second.first);
                            pad_spoke_w = std::max(150.0, rit->second.second);
                        }
                        for (std::size_t d_idx = 0; d_idx < kCardDirs.size(); ++d_idx) {
                            // Thread #6: only union genuinely unobstructed spokes from the thermal audit,
                            // and verify continuous surviving copper along the spoke corridor so a severed
                            // spoke never bridges across foreign copper to an isolated island.
                            if (sp_it != zr.valid_pad_spokes.end() && !sp_it->second[d_idx]) continue;
                            const Vec2& dir = kCardDirs[d_idx];
                            const double edge_r = (dir.x != 0.0) ? hx : hy;
                            const double start_d = edge_r + 0.25 * pg.cell_um;
                            const double end_d = edge_r + pad_spoke_gap + 0.5 * pad_spoke_w;
                            const int nsteps = std::max(1, static_cast<int>(std::ceil((end_d - start_d) / (0.5 * pg.cell_um))));
                            int landed_cid = -1;
                            bool unbroken = true;
                            for (int st = 0; st <= nsteps; ++st) {
                                const double dist = start_d + (end_d - start_d) * (static_cast<double>(st) / static_cast<double>(nsteps));
                                const Vec2 pt{pc.x + dir.x * dist, pc.y + dir.y * dist};
                                const int gx = static_cast<int>(std::floor((pt.x - pg.x0) / pg.cell_um));
                                const int gy = static_cast<int>(std::floor((pt.y - pg.y0) / pg.cell_um));
                                if (gx < 0 || gx >= pg.nx || gy < 0 || gy >= pg.ny) {
                                    unbroken = false;
                                    break;
                                }
                                const int cid = zr.comp_id[pg.cidx(gx, gy)];
                                if (cid < 0) {
                                    // Allow the first sample if it still sits inside pad copper (d <= 0 carved).
                                    bool inside_pad = false;
                                    for (const Shape* sh : lshapes) {
                                        if (dist_point_shape(pt, *sh) <= 0.5 * pg.cell_um) {
                                            inside_pad = true;
                                            break;
                                        }
                                    }
                                    if (!inside_pad) {
                                        unbroken = false;
                                        break;
                                    }
                                } else {
                                    landed_cid = cid;
                                }
                            }
                            if (unbroken && landed_cid >= 0) {
                                nc.uf_union(static_cast<int>(pki),
                                            static_cast<int>(ioff + static_cast<std::size_t>(landed_cid)));
                            }
                        }
                    }
                }
            }
            return nc;
        };

        auto active_component_roots = [&](NetConnectivity& nc) -> std::vector<int> {
            std::set<int> roots;
            for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                roots.insert(nc.uf_find(static_cast<int>(pki)));
            }
            for (std::size_t vi = 0; vi < nc.vias.size(); ++vi) {
                roots.insert(nc.uf_find(static_cast<int>(nc.via_off + vi)));
            }
            return std::vector<int>(roots.begin(), roots.end());
        };

        NetConnectivity nc = build_connectivity();
        std::vector<int> init_roots = active_component_roots(nc);
        const int initial_disconnected = std::max(0, static_cast<int>(init_roots.size()) - 1);
        if (initial_disconnected == 0) continue;

        const int via_ps = bn.via >= 0 ? bn.via : (board.vias.empty() ? -1 : 0);
        auto find_via_ps_spanning = [&](int l0, int l1) -> int {
            auto spans_both = [&](int ps_idx) -> bool {
                if (ps_idx < 0 || static_cast<std::size_t>(ps_idx) >= board.vias.size()) return false;
                const LayerSpan sp = effective_via_span(board, board.vias[static_cast<std::size_t>(ps_idx)]);
                return via_touches_layer(sp, l0) && via_touches_layer(sp, l1);
            };
            if (spans_both(via_ps)) return via_ps;
            for (std::size_t i = 0; i < board.vias.size(); ++i) {
                if (spans_both(static_cast<int>(i))) return static_cast<int>(i);
            }
            return -1;
        };
        const double def_w = board.default_width > 0.0 ? board.default_width : 125.0;
        const double bridge_w = std::max({bn.width > 0.0 ? bn.width : def_w, bn.min_width, def_w});
        const double narrow_w = std::max(bn.min_width, def_w);
        const double via_r = (via_ps >= 0 && static_cast<std::size_t>(via_ps) < board.vias.size())
                                 ? 0.5 * board.vias[static_cast<std::size_t>(via_ps)].diameter
                                 : 0.0;

        // Deterministic candidate layer ordering for opposite-layer bridging tracks:
        // prefer non-plane outer layers first, then outer layers, then non-whole-plane inner layers.
        std::set<int> net_plane_layers;
        for (const auto& zr : rasters) net_plane_layers.insert(zr.layer);
        std::vector<int> route_layers;
        for (int l : {0, nl - 1}) {
            if (l >= 0 && l < nl && !net_plane_layers.count(l) &&
                std::find(route_layers.begin(), route_layers.end(), l) == route_layers.end()) {
                route_layers.push_back(l);
            }
        }
        for (int l : {0, nl - 1}) {
            if (l >= 0 && l < nl && std::find(route_layers.begin(), route_layers.end(), l) == route_layers.end()) {
                route_layers.push_back(l);
            }
        }
        for (int l = 1; l < nl - 1; ++l) {
            if (!whole_inner_layer[static_cast<std::size_t>(l)]) route_layers.push_back(l);
        }

        auto try_commit_verified = [&](const std::vector<RoutedVia>& new_vias,
                                       const std::vector<RoutedWire>& new_wires) -> bool {
            NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
            const std::size_t old_v = nr.vias.size();
            const std::size_t old_w = nr.wires.size();
            for (const auto& v : new_vias) nr.vias.push_back(v);
            for (const auto& w : new_wires) nr.wires.push_back(w);
            if (!detail::verify_routes_raw(board, res, opt_with_margin).empty()) {
                nr.vias.resize(old_v);
                nr.wires.resize(old_w);
                return false;
            }
            report.bridge_vias_placed += static_cast<int>(new_vias.size());
            report.bridge_wires_placed += static_cast<int>(new_wires.size());
            return true;
        };

        // Compute optional per-layer stepped bridge widths when this net has declared current demands.
        const NetWidthStepPlan net_wplan =
            raw_opt.net_currents.empty() ? NetWidthStepPlan{} : plan_net_width_steps(board, ni, raw_opt);
        auto stepped_bridge_width_for_layer = [&](int layer) -> double {
            if (layer >= 0 && static_cast<std::size_t>(layer) < net_wplan.governing_per_layer.size() &&
                net_wplan.governing_per_layer[static_cast<std::size_t>(layer)].resolved) {
                return std::max(bridge_w, net_wplan.governing_per_layer[static_cast<std::size_t>(layer)].required_width_um);
            }
            return bridge_w;
        };

        // Helper: sample center + inset perimeter anchor points for large/boxed/castellated pads
        // so bridge A* escapes out of whichever side of a boxed thermal pad is unobstructed.
        auto collect_pad_anchor_pts = [&](const Pad& pad, int layer) -> std::vector<Vec2> {
            std::vector<Vec2> pts;
            pts.push_back(pad.pos);
            Box pbb;
            for (const auto& cs : pad.copper) {
                if (cs.layer == -1 || cs.layer == layer) pbb.add(cs.shape.bbox());
            }
            if (!pbb.empty()) {
                const double hx = 0.5 * (pbb.x1 - pbb.x0);
                const double hy = 0.5 * (pbb.y1 - pbb.y0);
                if (hx > 200.0 || hy > 200.0) {
                    const Vec2 pc{0.5 * (pbb.x0 + pbb.x1), 0.5 * (pbb.y0 + pbb.y1)};
                    const double ix = std::max(0.0, hx - std::min(50.0, 0.2 * hx));
                    const double iy = std::max(0.0, hy - std::min(50.0, 0.2 * hy));
                    if (ix > 50.0) {
                        pts.push_back({pc.x + ix, pc.y});
                        pts.push_back({pc.x - ix, pc.y});
                    }
                    if (iy > 50.0) {
                        pts.push_back({pc.x, pc.y + iy});
                        pts.push_back({pc.x, pc.y - iy});
                    }
                }
            }
            return pts;
        };

        // Helper: collect legal via sites inside surviving pour cells belonging to `target_comp`
        // (or another ACTIVE component in `active_roots` when match_equal == false).
        auto collect_pour_via_sites = [&](NetConnectivity& cur_nc, int target_comp, bool match_equal,
                                          const std::set<int>& active_roots,
                                          int skip_layer, Vec2 ref_pt, int max_sites)
            -> std::vector<std::tuple<double, Vec2, int>> {
            std::vector<std::tuple<double, Vec2, int>> cands;
            if (via_ps < 0) return cands;
            const double clr = detail::net_clearance(board, ni, opt_with_margin);
            const double inset = via_r + clr + 10.0;
            for (std::size_t r = 0; r < rasters.size(); ++r) {
                const ZoneRaster& zr = rasters[r];
                if (zr.layer == skip_layer) continue;
                if (skip_layer >= 0 && find_via_ps_spanning(zr.layer, skip_layer) != via_ps) continue;
                const PlannedPlaneZone& pz = report.zones[zidxs[r]];
                const PlaneGrid& pg = zr.pg;
                const std::size_t ioff = cur_nc.zone_isl_off[r];
                for (int gy = 0; gy < pg.ny; ++gy) {
                    for (int gx = 0; gx < pg.nx; ++gx) {
                        const int cid = zr.comp_id[pg.cidx(gx, gy)];
                        if (cid < 0) continue;
                        const int root = cur_nc.uf_find(static_cast<int>(ioff + static_cast<std::size_t>(cid)));
                        if (match_equal ? (root != target_comp)
                                        : (root == target_comp || active_roots.count(root) == 0)) continue;
                        const Vec2 pos = pg.cell_center(gx, gy);
                        if (!inside_inset_poly(pos, pz.outline_dsn, inset)) continue;
                        cands.push_back({norm(pos - ref_pt), pos, root});
                    }
                }
            }
            std::sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) {
                const long long da = std::llround(std::get<0>(a) * 1e3);
                const long long db = std::llround(std::get<0>(b) * 1e3);
                if (da != db) return da < db;
                const long long ya = std::llround(std::get<1>(a).y * 1e3);
                const long long yb = std::llround(std::get<1>(b).y * 1e3);
                if (ya != yb) return ya < yb;
                return std::get<1>(a).x < std::get<1>(b).x;
            });
            std::vector<std::tuple<double, Vec2, int>> legal;
            const double min_sp = std::max(400.0, 2.0 * via_r);
            for (const auto& [d, pos, root] : cands) {
                if (static_cast<int>(legal.size()) >= max_sites) break;
                bool dup = false;
                for (const auto& [ld, lpos, lroot] : legal) {
                    (void)ld;
                    (void)lroot;
                    if (norm(pos - lpos) < min_sp) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                if (!via_pos_legal(ni, via_ps, pos)) continue;
                legal.push_back({d, pos, root});
            }
            return legal;
        };

        // Strategy 1: direct 1-via cross-layer stitch where two distinct active components overlap
        // across >= 2 plane layers, OR (when allow_same_net_smd is true) where a boxed same-net
        // SMD pad sits directly above a surviving pour of another active component (works even on
        // 1-plane 2-layer boards such as GND:B.Cu).
        auto try_direct_cross_layer_stitch = [&](NetConnectivity& cur_nc, int comp_root, int main_rt,
                                                 const std::set<int>& active_roots,
                                                 bool allow_same_net_smd = false) -> bool {
            if (via_ps < 0 || (!allow_same_net_smd && rasters.size() < 2) || rasters.empty()) return false;
            const double clr = detail::net_clearance(board, ni, opt_with_margin);
            const double inset = via_r + clr + 10.0;
            struct OverlapCand {
                double score = 0.0;
                Vec2 pos;
                int other_root = -1;
                int ps_idx = -1;
            };
            std::vector<OverlapCand> cands;
            for (std::size_t r1 = 0; rasters.size() >= 2 && r1 < rasters.size(); ++r1) {
                const ZoneRaster& z1 = rasters[r1];
                const PlannedPlaneZone& pz1 = report.zones[zidxs[r1]];
                const std::size_t io1 = cur_nc.zone_isl_off[r1];
                for (std::size_t r2 = 0; r2 < rasters.size(); ++r2) {
                    if (r1 == r2 || rasters[r2].layer == z1.layer) continue;
                    const int span_ps = find_via_ps_spanning(z1.layer, rasters[r2].layer);
                    if (span_ps < 0) continue;
                    const ZoneRaster& z2 = rasters[r2];
                    const PlannedPlaneZone& pz2 = report.zones[zidxs[r2]];
                    const std::size_t io2 = cur_nc.zone_isl_off[r2];
                    for (int gy = 0; gy < z1.pg.ny; ++gy) {
                        for (int gx = 0; gx < z1.pg.nx; ++gx) {
                            const int c1 = z1.comp_id[z1.pg.cidx(gx, gy)];
                            if (c1 < 0) continue;
                            const int root1 = cur_nc.uf_find(static_cast<int>(io1 + static_cast<std::size_t>(c1)));
                            if (root1 != comp_root) continue;
                            const Vec2 pos = z1.pg.cell_center(gx, gy);
                            const int gx2 = static_cast<int>(std::floor((pos.x - z2.pg.x0) / z2.pg.cell_um));
                            const int gy2 = static_cast<int>(std::floor((pos.y - z2.pg.y0) / z2.pg.cell_um));
                            if (gx2 < 0 || gx2 >= z2.pg.nx || gy2 < 0 || gy2 >= z2.pg.ny) continue;
                            const int c2 = z2.comp_id[z2.pg.cidx(gx2, gy2)];
                            if (c2 < 0) continue;
                            const int root2 = cur_nc.uf_find(static_cast<int>(io2 + static_cast<std::size_t>(c2)));
                            if (root2 == comp_root || active_roots.count(root2) == 0) continue;
                            if (!inside_inset_poly(pos, pz1.outline_dsn, inset) ||
                                !inside_inset_poly(pos, pz2.outline_dsn, inset)) {
                                continue;
                            }
                            // Score by local surviving-neighbor count (prefer open copper centers).
                            int open_nbr = 0;
                            for (int dy = -2; dy <= 2; ++dy) {
                                for (int dx = -2; dx <= 2; ++dx) {
                                    const int xx = gx + dx, yy = gy + dy;
                                    if (xx >= 0 && xx < z1.pg.nx && yy >= 0 && yy < z1.pg.ny &&
                                        z1.surviving[z1.pg.cidx(xx, yy)]) {
                                        ++open_nbr;
                                    }
                                    const int x2 = gx2 + dx, y2 = gy2 + dy;
                                    if (x2 >= 0 && x2 < z2.pg.nx && y2 >= 0 && y2 < z2.pg.ny &&
                                        z2.surviving[z2.pg.cidx(x2, y2)]) {
                                        ++open_nbr;
                                    }
                                }
                            }
                            const double main_bonus = (root2 == main_rt) ? 1000.0 : 0.0;
                            cands.push_back({main_bonus + static_cast<double>(open_nbr), pos, root2, span_ps});
                        }
                    }
                }
            }
            // When allow_same_net_smd is on, also test centers/interior of same-net single-layer SMD pads
            // in `comp_root` whose position sits directly over a surviving pour cell of another component!
            if (allow_same_net_smd) {
                for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                    if (cur_nc.uf_find(static_cast<int>(pki)) != comp_root) continue;
                    const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[pki])];
                    int pad_l = -1;
                    for (const auto& cs : pad.copper) {
                        if (cs.layer >= 0) {
                            pad_l = cs.layer;
                            break;
                        }
                    }
                    if (pad_l < 0) continue;
                    for (std::size_t r2 = 0; r2 < rasters.size(); ++r2) {
                        const ZoneRaster& z2 = rasters[r2];
                        if (pad.on_layer(z2.layer)) continue;
                        const int span_ps = find_via_ps_spanning(pad_l, z2.layer);
                        if (span_ps < 0) continue;
                        const PlannedPlaneZone& pz2 = report.zones[zidxs[r2]];
                        const std::size_t io2 = cur_nc.zone_isl_off[r2];
                        Box pbb;
                        for (const auto& cs : pad.copper) pbb.add(cs.shape.bbox());
                        if (pbb.empty()) continue;
                        const int gx0 = std::max(0, static_cast<int>(std::floor((pbb.x0 - z2.pg.x0) / z2.pg.cell_um)));
                        const int gx1 = std::min(z2.pg.nx - 1, static_cast<int>(std::floor((pbb.x1 - z2.pg.x0) / z2.pg.cell_um)));
                        const int gy0 = std::max(0, static_cast<int>(std::floor((pbb.y0 - z2.pg.y0) / z2.pg.cell_um)));
                        const int gy1 = std::min(z2.pg.ny - 1, static_cast<int>(std::floor((pbb.y1 - z2.pg.y0) / z2.pg.cell_um)));
                        for (int gy = gy0; gy <= gy1; ++gy) {
                            for (int gx = gx0; gx <= gx1; ++gx) {
                                const int c2 = z2.comp_id[z2.pg.cidx(gx, gy)];
                                if (c2 < 0) continue;
                                const int root2 = cur_nc.uf_find(static_cast<int>(io2 + static_cast<std::size_t>(c2)));
                                if (root2 == comp_root || active_roots.count(root2) == 0) continue;
                                const Vec2 pos = z2.pg.cell_center(gx, gy);
                                if (!inside_inset_poly(pos, pz2.outline_dsn, inset)) continue;
                                const double sc_smd = (root2 == main_rt) ? 1001.0 : 1.0;
                                cands.push_back({sc_smd, pos, root2, span_ps});
                            }
                        }
                    }
                }
            }
            std::sort(cands.begin(), cands.end(), [](const OverlapCand& a, const OverlapCand& b) {
                if (a.score != b.score) return a.score > b.score;
                const long long ya = std::llround(a.pos.y * 1e3), yb = std::llround(b.pos.y * 1e3);
                if (ya != yb) return ya < yb;
                const long long xa = std::llround(a.pos.x * 1e3), xb = std::llround(b.pos.x * 1e3);
                if (xa != xb) return xa < xb;
                return a.ps_idx < b.ps_idx;
            });
            int tried = 0;
            for (const OverlapCand& oc : cands) {
                if (stopped()) return false;
                if (tried >= 40) break;
                if (!via_pos_legal(ni, oc.ps_idx, oc.pos, allow_same_net_smd)) continue;
                ++tried;
                if (try_commit_verified({{oc.ps_idx, oc.pos}}, {})) return true;
            }
            return false;
        };

        // Strategy 2: 0/1/2-via octilinear bridge track on an alternate (or same) layer.
        struct Anchor {
            Vec2 pos;
            bool need_via = false;
            int comp = -1;
        };
        auto try_layer_track_bridge = [&](NetConnectivity& cur_nc, int comp_root,
                                          const std::set<int>& active_roots, int layer, double w) -> bool {
            std::vector<ForeignSeg> fsegs;
            std::vector<ForeignVia> fvias;
            build_foreign_layer_cache(ni, layer, fsegs, fvias);

            // Compute rough centroid of comp_root and closest point in other active components.
            Box cbb, obb;
            for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                const Vec2 pt = board.pads[static_cast<std::size_t>(on_board_pads[pki])].pos;
                if (cur_nc.uf_find(static_cast<int>(pki)) == comp_root) cbb.add(pt);
                else obb.add(pt);
            }
            for (std::size_t vi = 0; vi < cur_nc.vias.size(); ++vi) {
                if (cur_nc.uf_find(static_cast<int>(cur_nc.via_off + vi)) == comp_root) cbb.add(cur_nc.vias[vi].pos);
                else obb.add(cur_nc.vias[vi].pos);
            }
            if (cbb.empty() || obb.empty()) return false;
            const Vec2 comp_center{0.5 * (cbb.x0 + cbb.x1), 0.5 * (cbb.y0 + cbb.y1)};
            const Vec2 other_center{0.5 * (obb.x0 + obb.x1), 0.5 * (obb.y0 + obb.y1)};

            std::vector<Anchor> sources, targets;
            // 0-via anchors: pads (center + perimeter for large/boxed pads), vias, wire endpoints on `layer`.
            for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[pki])];
                if (!pad.on_layer(layer)) continue;
                const int r = cur_nc.uf_find(static_cast<int>(pki));
                for (const Vec2& apt : collect_pad_anchor_pts(pad, layer)) {
                    if (r == comp_root) sources.push_back({apt, false, r});
                    else targets.push_back({apt, false, r});
                }
            }
            for (std::size_t vi = 0; vi < cur_nc.vias.size(); ++vi) {
                const EffectiveVia& ev = cur_nc.vias[vi];
                if (ev.diameter <= 0.0 || !via_touches_layer(ev.span, layer)) continue;
                const int r = cur_nc.uf_find(static_cast<int>(cur_nc.via_off + vi));
                if (r == comp_root) sources.push_back({ev.pos, false, r});
                else targets.push_back({ev.pos, false, r});
            }
            for (std::size_t wi = 0; wi < cur_nc.wires.size(); ++wi) {
                const RoutedWire& rw = cur_nc.wires[wi];
                if (rw.layer != layer || rw.pts.empty()) continue;
                const int r = cur_nc.uf_find(static_cast<int>(cur_nc.wire_off + wi));
                if (r == comp_root) {
                    sources.push_back({rw.pts.front(), false, r});
                    if (rw.pts.size() > 1) sources.push_back({rw.pts.back(), false, r});
                } else {
                    targets.push_back({rw.pts.front(), false, r});
                    if (rw.pts.size() > 1) targets.push_back({rw.pts.back(), false, r});
                }
            }

            // 0-via anchors on surviving pour cells when `layer` itself holds a pour of `ni`.
            for (std::size_t r = 0; r < rasters.size(); ++r) {
                const ZoneRaster& zr = rasters[r];
                if (zr.layer != layer) continue;
                const std::size_t ioff = cur_nc.zone_isl_off[r];
                const PlaneGrid& pg = zr.pg;
                const int stride = (pg.nx * pg.ny > 40000) ? 2 : 1;
                std::vector<std::tuple<double, Vec2, int>> s_cells, t_cells;
                for (int gy = 0; gy < pg.ny; gy += stride) {
                    for (int gx = 0; gx < pg.nx; gx += stride) {
                        const int cid = zr.comp_id[pg.cidx(gx, gy)];
                        if (cid < 0) continue;
                        const int root = cur_nc.uf_find(static_cast<int>(ioff + static_cast<std::size_t>(cid)));
                        const Vec2 pt = pg.cell_center(gx, gy);
                        if (root == comp_root) s_cells.push_back({norm(pt - other_center), pt, root});
                        else if (active_roots.count(root) != 0) t_cells.push_back({norm(pt - comp_center), pt, root});
                    }
                }
                auto take_nearest = [](std::vector<std::tuple<double, Vec2, int>>& vec, std::vector<Anchor>& dst,
                                       int cap, double min_sp) {
                    std::sort(vec.begin(), vec.end(), [](const auto& a, const auto& b) {
                        const long long da = std::llround(std::get<0>(a) * 1e3);
                        const long long db = std::llround(std::get<0>(b) * 1e3);
                        if (da != db) return da < db;
                        const long long ya = std::llround(std::get<1>(a).y * 1e3);
                        const long long yb = std::llround(std::get<1>(b).y * 1e3);
                        if (ya != yb) return ya < yb;
                        const long long xa = std::llround(std::get<1>(a).x * 1e3);
                        const long long xb = std::llround(std::get<1>(b).x * 1e3);
                        if (xa != xb) return xa < xb;
                        return std::get<2>(a) < std::get<2>(b);
                    });
                    std::vector<Vec2> chosen;
                    for (const auto& item : vec) {
                        if (static_cast<int>(chosen.size()) >= cap) break;
                        const Vec2 pt = std::get<1>(item);
                        bool dup = false;
                        for (const Vec2& cp : chosen) {
                            if (norm(pt - cp) < min_sp) {
                                dup = true;
                                break;
                            }
                        }
                        if (dup) continue;
                        chosen.push_back(pt);
                        dst.push_back({pt, false, std::get<2>(item)});
                    }
                };
                take_nearest(s_cells, sources, 40, 500.0);
                take_nearest(t_cells, targets, 64, 600.0);
            }

            // 1-via anchors: legal new via sites inside surviving pour cells on OTHER layers.
            for (const auto& [d, pos, root] :
                 collect_pour_via_sites(cur_nc, comp_root, /*match_equal=*/true, active_roots, layer, other_center, 16)) {
                (void)d;
                sources.push_back({pos, true, root});
            }
            for (const auto& [d, pos, root] :
                 collect_pour_via_sites(cur_nc, comp_root, /*match_equal=*/false, active_roots, layer, comp_center, 32)) {
                (void)d;
                targets.push_back({pos, true, root});
            }
            if (sources.empty() || targets.empty()) return false;

            // Find closest source-target pair to focus the routing window.
            double best_pair_d = std::numeric_limits<double>::infinity();
            Vec2 best_s = sources.front().pos, best_t = targets.front().pos;
            for (const auto& s : sources) {
                for (const auto& t : targets) {
                    const double d = norm(s.pos - t.pos);
                    if (d < best_pair_d) {
                        best_pair_d = d;
                        best_s = s.pos;
                        best_t = t.pos;
                    }
                }
            }

            // Try tight window first (fast), then wider board window if needed.
            Box board_bb = board.outline_bbox();
            if (board_bb.empty()) {
                board_bb = cbb;
                board_bb.add(Vec2{obb.x0, obb.y0});
                board_bb.add(Vec2{obb.x1, obb.y1});
            }

            for (int pass = 0; pass < 2; ++pass) {
                Box wbb;
                if (pass == 0) {
                    wbb.add(best_s);
                    wbb.add(best_t);
                    wbb = wbb.inflated(std::max(3000.0, best_pair_d * 0.5));
                    if (!board_bb.empty()) {
                        wbb.x0 = std::max(wbb.x0, board_bb.x0);
                        wbb.y0 = std::max(wbb.y0, board_bb.y0);
                        wbb.x1 = std::min(wbb.x1, board_bb.x1);
                        wbb.y1 = std::min(wbb.y1, board_bb.y1);
                    }
                } else {
                    wbb = board_bb;
                }
                if (wbb.x1 - wbb.x0 < 200.0 || wbb.y1 - wbb.y0 < 200.0) continue;

                const double fine_step = std::clamp(0.5 * std::max(w, def_w), 60.0, 125.0);
                const PlaneGrid pg = make_raster_grid(wbb, pass == 0 ? fine_step : 150.0, pass == 0 ? 35000 : 50000);
                const int nx = pg.nx, ny = pg.ny;
                const std::size_t n = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);

                // Fast conservative interior obstacle pre-filter (only blocks cells strictly deep inside obstacles).
                std::vector<uint8_t> blocked(n, 0);
                const double half_w = 0.5 * w;
                const double clr_base = detail::net_clearance(board, ni, opt_with_margin);
                const double shrink = 0.75 * pg.cell_um;
                auto mark_seg_blk = [&](Vec2 a, Vec2 b, double r) {
                    const double rr = r - shrink;
                    if (rr <= 0.0) return;
                    const Box sbb{std::min(a.x, b.x) - rr, std::min(a.y, b.y) - rr,
                                  std::max(a.x, b.x) + rr, std::max(a.y, b.y) + rr};
                    const int gx0 = std::max(0, static_cast<int>(std::floor((sbb.x0 - pg.x0) / pg.cell_um)));
                    const int gx1 = std::min(nx - 1, static_cast<int>(std::floor((sbb.x1 - pg.x0) / pg.cell_um)));
                    const int gy0 = std::max(0, static_cast<int>(std::floor((sbb.y0 - pg.y0) / pg.cell_um)));
                    const int gy1 = std::min(ny - 1, static_cast<int>(std::floor((sbb.y1 - pg.y0) / pg.cell_um)));
                    for (int gy = gy0; gy <= gy1; ++gy) {
                        for (int gx = gx0; gx <= gx1; ++gx) {
                            if (dist_point_segment(pg.cell_center(gx, gy), a, b) <= rr) {
                                blocked[pg.cidx(gx, gy)] = 1;
                            }
                        }
                    }
                };
                for (const ForeignSeg& fs : fsegs) mark_seg_blk(fs.a, fs.b, half_w + fs.half_w + fs.need_cu);
                for (const ForeignVia& fv : fvias) {
                    const double rr =
                        std::max(half_w + fv.r + fv.need_cu,
                                 fv.dr > 0.0 ? half_w + 0.5 * fv.dr + opt_with_margin.hole_clearance_um : 0.0) -
                        shrink;
                    if (rr <= 0.0) continue;
                    const double rr2 = rr * rr;
                    const int gx0 = std::max(0, static_cast<int>(std::floor((fv.pos.x - rr - pg.x0) / pg.cell_um)));
                    const int gx1 = std::min(nx - 1, static_cast<int>(std::floor((fv.pos.x + rr - pg.x0) / pg.cell_um)));
                    const int gy0 = std::max(0, static_cast<int>(std::floor((fv.pos.y - rr - pg.y0) / pg.cell_um)));
                    const int gy1 = std::min(ny - 1, static_cast<int>(std::floor((fv.pos.y + rr - pg.y0) / pg.cell_um)));
                    for (int gy = gy0; gy <= gy1; ++gy) {
                        for (int gx = gx0; gx <= gx1; ++gx) {
                            const Vec2 c = pg.cell_center(gx, gy);
                            const double dx = c.x - fv.pos.x, dy = c.y - fv.pos.y;
                            if (dx * dx + dy * dy <= rr2) blocked[pg.cidx(gx, gy)] = 1;
                        }
                    }
                }
                for (const Pad& pad : board.pads) {
                    if (pad.net == ni) continue;
                    const double rr = half_w + std::max(clr_base, detail::net_clearance(board, pad.net, opt_with_margin)) -
                                      shrink;
                    if (rr <= 0.0) continue;
                    for (const auto& cs : pad.copper) {
                        if (cs.layer != -1 && cs.layer != layer) continue;
                        Box pbb = cs.shape.bbox().inflated(rr);
                        const int gx0 = std::max(0, static_cast<int>(std::floor((pbb.x0 - pg.x0) / pg.cell_um)));
                        const int gx1 = std::min(nx - 1, static_cast<int>(std::floor((pbb.x1 - pg.x0) / pg.cell_um)));
                        const int gy0 = std::max(0, static_cast<int>(std::floor((pbb.y0 - pg.y0) / pg.cell_um)));
                        const int gy1 = std::min(ny - 1, static_cast<int>(std::floor((pbb.y1 - pg.y0) / pg.cell_um)));
                        for (int gy = gy0; gy <= gy1; ++gy) {
                            for (int gx = gx0; gx <= gx1; ++gx) {
                                if (dist_point_shape(pg.cell_center(gx, gy), cs.shape) <= rr) {
                                    blocked[pg.cidx(gx, gy)] = 1;
                                }
                            }
                        }
                    }
                }

                // Map target anchors onto legal nearby grid cells (2x2 enclosing cells).
                std::vector<int> goal_anchor(n, -1);
                std::vector<Vec2> goal_pts;
                for (std::size_t ti = 0; ti < targets.size(); ++ti) {
                    const Anchor& ta = targets[ti];
                    const int gx = static_cast<int>(std::floor((ta.pos.x - pg.x0) / pg.cell_um));
                    const int gy = static_cast<int>(std::floor((ta.pos.y - pg.y0) / pg.cell_um));
                    for (int dy = -2; dy <= 2; ++dy) {
                        for (int dx = -2; dx <= 2; ++dx) {
                            const int xx = gx + dx, yy = gy + dy;
                            if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                            const std::size_t ci = pg.cidx(xx, yy);
                            if (blocked[ci]) continue;
                            if (goal_anchor[ci] >= 0 && !targets[static_cast<std::size_t>(goal_anchor[ci])].need_via &&
                                ta.need_via) {
                                continue;
                            }
                            if (!seg_legal_cached(ni, layer, pg.cell_center(xx, yy), ta.pos, w, fsegs, fvias)) continue;
                            goal_anchor[ci] = static_cast<int>(ti);
                            goal_pts.push_back(pg.cell_center(xx, yy));
                        }
                    }
                }
                if (goal_pts.empty()) continue;

                // Heuristic: octile distance in cells to nearest target bbox.
                Box gbox;
                for (const Vec2& gp : goal_pts) gbox.add(gp);
                auto heur = [&](int gx, int gy) -> float {
                    const Vec2 c = pg.cell_center(gx, gy);
                    const double dx = c.x < gbox.x0 ? (gbox.x0 - c.x) : (c.x > gbox.x1 ? (c.x - gbox.x1) : 0.0);
                    const double dy = c.y < gbox.y0 ? (gbox.y0 - c.y) : (c.y > gbox.y1 ? (c.y - gbox.y1) : 0.0);
                    const double mn = std::min(dx, dy), mx = std::max(dx, dy);
                    return static_cast<float>((mx - mn + mn * 1.41421356237) / pg.cell_um);
                };

                const float kInf = std::numeric_limits<float>::infinity();
                std::vector<float> gcost(n, kInf);
                std::vector<int> parent(n, -1);
                std::vector<int> start_anchor(n, -1);
                std::vector<uint8_t> closed(n, 0);
                using PQItem = std::pair<float, int>;
                std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;

                // Direct 0-step check: can any source connect straight to any target with 1 legal segment?
                for (std::size_t si = 0; si < sources.size(); ++si) {
                    for (std::size_t ti = 0; ti < targets.size(); ++ti) {
                        if (norm(sources[si].pos - targets[ti].pos) > 3500.0) continue;
                        if (sources[si].need_via && targets[ti].need_via &&
                            norm(sources[si].pos - targets[ti].pos) <
                                std::max(2.0 * via_r + 20.0, opt_with_margin.hole_to_hole_um + 20.0)) {
                            continue;
                        }
                        if (!seg_legal_cached(ni, layer, sources[si].pos, targets[ti].pos, w, fsegs, fvias)) continue;
                        std::vector<RoutedVia> nv;
                        if (sources[si].need_via) nv.push_back({via_ps, sources[si].pos});
                        if (targets[ti].need_via) nv.push_back({via_ps, targets[ti].pos});
                        std::vector<RoutedWire> nw;
                        if (norm(sources[si].pos - targets[ti].pos) >= 1.0) {
                            nw.push_back({layer, w, {sources[si].pos, targets[ti].pos}});
                        }
                        if (try_commit_verified(nv, nw)) return true;
                    }
                }

                // Seed A* from legal enclosing cells of source anchors.
                for (std::size_t si = 0; si < sources.size(); ++si) {
                    const Anchor& sa = sources[si];
                    const int gx = static_cast<int>(std::floor((sa.pos.x - pg.x0) / pg.cell_um));
                    const int gy = static_cast<int>(std::floor((sa.pos.y - pg.y0) / pg.cell_um));
                    const float base_c = sa.need_via ? 18.0f : 0.0f;
                    for (int dy = -2; dy <= 2; ++dy) {
                        for (int dx = -2; dx <= 2; ++dx) {
                            const int xx = gx + dx, yy = gy + dy;
                            if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                            const std::size_t ci = pg.cidx(xx, yy);
                            if (blocked[ci]) continue;
                            const Vec2 cc = pg.cell_center(xx, yy);
                            if (!seg_legal_cached(ni, layer, sa.pos, cc, w, fsegs, fvias)) continue;
                            const float sc = base_c + static_cast<float>(norm(cc - sa.pos) / pg.cell_um);
                            if (sc < gcost[ci]) {
                                gcost[ci] = sc;
                                parent[ci] = -1;
                                start_anchor[ci] = static_cast<int>(si);
                                pq.push({sc + heur(xx, yy), static_cast<int>(ci)});
                            }
                        }
                    }
                }

                static constexpr int kDx8[8] = {1, 1, 0, -1, -1, -1, 0, 1};
                static constexpr int kDy8[8] = {0, 1, 1, 1, 0, -1, -1, -1};
                static constexpr float kStep8[8] = {1.0f, 1.41421356f, 1.0f, 1.41421356f,
                                                    1.0f, 1.41421356f, 1.0f, 1.41421356f};
                int expansions = 0;
                const int max_exp = (pass == 0) ? 16000 : 28000;
                int found_goal = -1;
                if (!pq.empty()) ++stats.searches;
                while (!pq.empty() && expansions < max_exp) {
                    if ((expansions & 63) == 0 && stopped()) break;
                    const auto [f, cur] = pq.top();
                    pq.pop();
                    (void)f;
                    const std::size_t u = static_cast<std::size_t>(cur);
                    if (closed[u]) continue;
                    closed[u] = 1;
                    ++expansions;
                    if (goal_anchor[u] >= 0) {
                        found_goal = cur;
                        break;
                    }
                    const int cx = cur % nx, cy = cur / nx;
                    const Vec2 cp = pg.cell_center(cx, cy);
                    for (int d = 0; d < 8; ++d) {
                        const int xx = cx + kDx8[d], yy = cy + kDy8[d];
                        if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                        const std::size_t v = pg.cidx(xx, yy);
                        if (closed[v] || blocked[v]) continue;
                        const float ng = gcost[u] + kStep8[d];
                        if (ng >= gcost[v]) continue;
                        if (!seg_legal_cached(ni, layer, cp, pg.cell_center(xx, yy), w, fsegs, fvias)) continue;
                        gcost[v] = ng;
                        parent[v] = cur;
                        start_anchor[v] = start_anchor[u];
                        pq.push({ng + heur(xx, yy), static_cast<int>(v)});
                    }
                }
                stats.expansions += expansions;
                if (stopped()) return false;

                if (found_goal >= 0) {
                    const Anchor& sa = sources[static_cast<std::size_t>(start_anchor[static_cast<std::size_t>(found_goal)])];
                    const Anchor& ta = targets[static_cast<std::size_t>(goal_anchor[static_cast<std::size_t>(found_goal)])];
                    std::vector<Vec2> pts;
                    for (int c = found_goal; c >= 0; c = parent[static_cast<std::size_t>(c)]) {
                        pts.push_back(pg.cell_center(c % nx, c / nx));
                    }
                    std::reverse(pts.begin(), pts.end());
                    pts.insert(pts.begin(), sa.pos);
                    pts.push_back(ta.pos);
                    simplify_polyline(pts);

                    bool path_ok = (pts.size() >= 2);
                    for (std::size_t k = 0; path_ok && k + 1 < pts.size(); ++k) {
                        if (!seg_legal_cached(ni, layer, pts[k], pts[k + 1], w, fsegs, fvias)) path_ok = false;
                    }
                    if (path_ok) {
                        std::vector<RoutedVia> nv;
                        if (sa.need_via) nv.push_back({via_ps, sa.pos});
                        if (ta.need_via) nv.push_back({via_ps, ta.pos});
                        if (try_commit_verified(nv, {{layer, w, std::move(pts)}})) return true;
                    }
                }
            }
            return false;
        };

        // Iteratively bridge disconnected active components until 1 component remains or no legal bridge exists.
        const int max_iters = initial_disconnected * 2 + 4;
        std::set<int> failed_roots;
        for (int iter = 0; iter < max_iters && !stopped(); ++iter) {
            nc = build_connectivity();
            std::vector<int> roots = active_component_roots(nc);
            if (roots.size() <= 1) break;

            // Choose primary component (most pads, then most surviving cells, then smallest root id).
            std::map<int, int> comp_pads, comp_cells;
            for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                ++comp_pads[nc.uf_find(static_cast<int>(pki))];
            }
            for (std::size_t r = 0; r < rasters.size(); ++r) {
                for (std::size_t cid = 0; cid < rasters[r].island_cells.size(); ++cid) {
                    const int rt = nc.uf_find(static_cast<int>(nc.zone_isl_off[r] + cid));
                    comp_cells[rt] += rasters[r].island_cells[cid];
                }
            }
            int main_root = roots.front();
            for (int rt : roots) {
                if (comp_pads[rt] != comp_pads[main_root]) {
                    if (comp_pads[rt] > comp_pads[main_root]) main_root = rt;
                } else if (comp_cells[rt] != comp_cells[main_root]) {
                    if (comp_cells[rt] > comp_cells[main_root]) main_root = rt;
                }
            }

            const std::set<int> active_root_set(roots.begin(), roots.end());
            bool merged_any = false;
            for (int rt : roots) {
                if (stopped()) break;
                if (rt == main_root || failed_roots.count(rt)) continue;
                // Strategy 2b: 2-layer (F.Cu + B.Cu) octilinear bridge A* when single-layer
                // bridging is blocked by crossing foreign traces on both outer layers.
                auto try_two_layer_bridge = [&](NetConnectivity& cur_nc, int target_rt, double w) -> bool {
                    if (nl < 2 || stopped()) return false;
                    const int lyr[2] = {0, nl - 1};
                    const int two_via_ps = find_via_ps_spanning(lyr[0], lyr[1]);
                    if (two_via_ps < 0) return false;
                    std::vector<ForeignSeg> fsegs2[2];
                    std::vector<ForeignVia> fvias2[2];
                    for (int b = 0; b < 2; ++b) build_foreign_layer_cache(ni, lyr[b], fsegs2[b], fvias2[b]);

                    Box cbb, obb;
                    for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                        const Vec2 pt = board.pads[static_cast<std::size_t>(on_board_pads[pki])].pos;
                        if (cur_nc.uf_find(static_cast<int>(pki)) == target_rt) cbb.add(pt);
                        else obb.add(pt);
                    }
                    for (std::size_t vi = 0; vi < cur_nc.vias.size(); ++vi) {
                        if (cur_nc.uf_find(static_cast<int>(cur_nc.via_off + vi)) == target_rt) cbb.add(cur_nc.vias[vi].pos);
                        else obb.add(cur_nc.vias[vi].pos);
                    }
                    if (cbb.empty() || obb.empty()) return false;
                    const Vec2 comp_center{0.5 * (cbb.x0 + cbb.x1), 0.5 * (cbb.y0 + cbb.y1)};
                    const Vec2 other_center{0.5 * (obb.x0 + obb.x1), 0.5 * (obb.y0 + obb.y1)};

                    struct LAnchor {
                        int lbit = 0;
                        Vec2 pos;
                        bool need_via = false;
                        int comp = -1;
                    };
                    std::vector<LAnchor> srcs, tgts;
                    for (int b = 0; b < 2; ++b) {
                        const int l = lyr[b];
                        for (std::size_t pki = 0; pki < on_board_pads.size(); ++pki) {
                            const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[pki])];
                            if (!pad.on_layer(l)) continue;
                            const int r = cur_nc.uf_find(static_cast<int>(pki));
                            for (const Vec2& apt : collect_pad_anchor_pts(pad, l)) {
                                if (r == target_rt) srcs.push_back({b, apt, false, r});
                                else tgts.push_back({b, apt, false, r});
                            }
                        }
                        for (std::size_t vi = 0; vi < cur_nc.vias.size(); ++vi) {
                            // Thread #7: only add existing-via zero-via anchors on layers inside its effective span.
                            const EffectiveVia& ev = cur_nc.vias[vi];
                            if (ev.diameter <= 0.0 || !via_touches_layer(ev.span, l)) continue;
                            const int r = cur_nc.uf_find(static_cast<int>(cur_nc.via_off + vi));
                            if (r == target_rt) srcs.push_back({b, ev.pos, false, r});
                            else tgts.push_back({b, ev.pos, false, r});
                        }
                        for (std::size_t wi = 0; wi < cur_nc.wires.size(); ++wi) {
                            const RoutedWire& rw = cur_nc.wires[wi];
                            if (rw.layer != l || rw.pts.empty()) continue;
                            const int r = cur_nc.uf_find(static_cast<int>(cur_nc.wire_off + wi));
                            if (r == target_rt) {
                                srcs.push_back({b, rw.pts.front(), false, r});
                                if (rw.pts.size() > 1) srcs.push_back({b, rw.pts.back(), false, r});
                            } else {
                                tgts.push_back({b, rw.pts.front(), false, r});
                                if (rw.pts.size() > 1) tgts.push_back({b, rw.pts.back(), false, r});
                            }
                        }
                        for (std::size_t r = 0; r < rasters.size(); ++r) {
                            const ZoneRaster& zr = rasters[r];
                            if (zr.layer != l) continue;
                            const std::size_t ioff = cur_nc.zone_isl_off[r];
                            const PlaneGrid& rpg = zr.pg;
                            const int st = (rpg.nx * rpg.ny > 40000) ? 2 : 1;
                            std::vector<std::tuple<double, Vec2, int>> sc, tc;
                            for (int gy = 0; gy < rpg.ny; gy += st) {
                                for (int gx = 0; gx < rpg.nx; gx += st) {
                                    const int cid = zr.comp_id[rpg.cidx(gx, gy)];
                                    if (cid < 0) continue;
                                    const int root = cur_nc.uf_find(static_cast<int>(ioff + static_cast<std::size_t>(cid)));
                                    const Vec2 pt = rpg.cell_center(gx, gy);
                                    if (root == target_rt) sc.push_back({norm(pt - other_center), pt, root});
                                    else if (active_root_set.count(root) != 0) tc.push_back({norm(pt - comp_center), pt, root});
                                }
                            }
                            auto add_top = [&](std::vector<std::tuple<double, Vec2, int>>& v, std::vector<LAnchor>& dst,
                                               int cap, double min_sp) {
                                std::sort(v.begin(), v.end(), [](const auto& a, const auto& c) {
                                    const long long da = std::llround(std::get<0>(a) * 1e3);
                                    const long long dc = std::llround(std::get<0>(c) * 1e3);
                                    if (da != dc) return da < dc;
                                    const long long ya = std::llround(std::get<1>(a).y * 1e3);
                                    const long long yc = std::llround(std::get<1>(c).y * 1e3);
                                    if (ya != yc) return ya < yc;
                                    const long long xa = std::llround(std::get<1>(a).x * 1e3);
                                    const long long xc = std::llround(std::get<1>(c).x * 1e3);
                                    if (xa != xc) return xa < xc;
                                    return std::get<2>(a) < std::get<2>(c);
                                });
                                std::vector<Vec2> chosen;
                                for (const auto& item : v) {
                                    if (static_cast<int>(chosen.size()) >= cap) break;
                                    const Vec2 pt = std::get<1>(item);
                                    bool dup = false;
                                    for (const Vec2& cp : chosen) {
                                        if (norm(pt - cp) < min_sp) {
                                            dup = true;
                                            break;
                                        }
                                    }
                                    if (dup) continue;
                                    chosen.push_back(pt);
                                    dst.push_back({b, pt, false, std::get<2>(item)});
                                }
                            };
                            add_top(sc, srcs, 40, 500.0);
                            add_top(tc, tgts, 64, 600.0);
                        }
                    }
                    // Also add legal 1-via sites from ANY plane layer (including inner split planes!).
                    for (const auto& [d, pos, root] :
                         collect_pour_via_sites(cur_nc, target_rt, /*match_equal=*/true, active_root_set, -1, other_center, 16)) {
                        (void)d;
                        srcs.push_back({0, pos, true, root});
                        srcs.push_back({1, pos, true, root});
                    }
                    for (const auto& [d, pos, root] :
                         collect_pour_via_sites(cur_nc, target_rt, /*match_equal=*/false, active_root_set, -1, comp_center, 24)) {
                        (void)d;
                        tgts.push_back({0, pos, true, root});
                        tgts.push_back({1, pos, true, root});
                    }
                    if (srcs.empty() || tgts.empty()) return false;

                    double best_d = std::numeric_limits<double>::infinity();
                    Vec2 bs = srcs.front().pos, bt = tgts.front().pos;
                    for (const auto& s : srcs) {
                        for (const auto& t : tgts) {
                            const double d = norm(s.pos - t.pos);
                            if (d < best_d) {
                                best_d = d;
                                bs = s.pos;
                                bt = t.pos;
                            }
                        }
                    }
                    Box board_bb = board.outline_bbox();
                    const double fine_step = std::clamp(0.5 * std::max(w, def_w), 62.0, 125.0);
                    for (int pass = 0; pass < 2; ++pass) {
                        Box wbb;
                        if (pass == 0) {
                            wbb.add(bs);
                            wbb.add(bt);
                            wbb = wbb.inflated(std::max(2800.0, best_d * 0.45));
                            if (!board_bb.empty()) {
                                wbb.x0 = std::max(wbb.x0, board_bb.x0);
                                wbb.y0 = std::max(wbb.y0, board_bb.y0);
                                wbb.x1 = std::min(wbb.x1, board_bb.x1);
                                wbb.y1 = std::min(wbb.y1, board_bb.y1);
                            }
                        } else {
                            wbb = board_bb.empty() ? cbb : board_bb;
                            if (board_bb.empty()) {
                                wbb.add(Vec2{obb.x0, obb.y0});
                                wbb.add(Vec2{obb.x1, obb.y1});
                            }
                        }
                        if (wbb.x1 - wbb.x0 < 200.0 || wbb.y1 - wbb.y0 < 200.0) continue;

                        const PlaneGrid pg = make_raster_grid(wbb, pass == 0 ? fine_step : 140.0, pass == 0 ? 22000 : 28000);
                        const int nx = pg.nx, ny = pg.ny;
                        const std::size_t n2d = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
                        const std::size_t ntot = 2 * n2d;

                        std::vector<int> goal_anc(ntot, -1);
                        std::vector<Vec2> gpts;
                        for (std::size_t ti = 0; ti < tgts.size(); ++ti) {
                            const LAnchor& ta = tgts[ti];
                            const int gx = static_cast<int>(std::floor((ta.pos.x - pg.x0) / pg.cell_um));
                            const int gy = static_cast<int>(std::floor((ta.pos.y - pg.y0) / pg.cell_um));
                            for (int dy = -2; dy <= 2; ++dy) {
                                for (int dx = -2; dx <= 2; ++dx) {
                                    const int xx = gx + dx, yy = gy + dy;
                                    if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                                    const std::size_t nid = static_cast<std::size_t>(ta.lbit) * n2d + pg.cidx(xx, yy);
                                    if (goal_anc[nid] >= 0 && !tgts[static_cast<std::size_t>(goal_anc[nid])].need_via && ta.need_via)
                                        continue;
                                    if (!seg_legal_cached(ni, lyr[ta.lbit], pg.cell_center(xx, yy), ta.pos, w,
                                                          fsegs2[ta.lbit], fvias2[ta.lbit]))
                                        continue;
                                    goal_anc[nid] = static_cast<int>(ti);
                                    gpts.push_back(pg.cell_center(xx, yy));
                                }
                            }
                        }
                        if (gpts.empty()) continue;

                        Box gbox;
                        for (const Vec2& gp : gpts) gbox.add(gp);
                        auto heur = [&](int gx, int gy) -> float {
                            const Vec2 c = pg.cell_center(gx, gy);
                            const double dx = c.x < gbox.x0 ? (gbox.x0 - c.x) : (c.x > gbox.x1 ? (c.x - gbox.x1) : 0.0);
                            const double dy = c.y < gbox.y0 ? (gbox.y0 - c.y) : (c.y > gbox.y1 ? (c.y - gbox.y1) : 0.0);
                            const double mn = std::min(dx, dy), mx = std::max(dx, dy);
                            return static_cast<float>((mx - mn + mn * 1.41421356237) / pg.cell_um);
                        };

                        const float kInf = std::numeric_limits<float>::infinity();
                        std::vector<float> gcost(ntot, kInf);
                        std::vector<int> parent(ntot, -1);
                        std::vector<int> start_anc(ntot, -1);
                        std::vector<uint8_t> closed(ntot, 0);
                        std::vector<int8_t> via_ok(n2d, -1);  // lazy cache: -1 unknown, 0 bad, 1 legal
                        using PQItem = std::pair<float, int>;
                        std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;

                        for (std::size_t si = 0; si < srcs.size(); ++si) {
                            const LAnchor& sa = srcs[si];
                            const int gx = static_cast<int>(std::floor((sa.pos.x - pg.x0) / pg.cell_um));
                            const int gy = static_cast<int>(std::floor((sa.pos.y - pg.y0) / pg.cell_um));
                            const float base_c = sa.need_via ? 16.0f : 0.0f;
                            for (int dy = -2; dy <= 2; ++dy) {
                                for (int dx = -2; dx <= 2; ++dx) {
                                    const int xx = gx + dx, yy = gy + dy;
                                    if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                                    const Vec2 cc = pg.cell_center(xx, yy);
                                    if (!seg_legal_cached(ni, lyr[sa.lbit], sa.pos, cc, w,
                                                          fsegs2[sa.lbit], fvias2[sa.lbit]))
                                        continue;
                                    const std::size_t nid = static_cast<std::size_t>(sa.lbit) * n2d + pg.cidx(xx, yy);
                                    const float sc = base_c + static_cast<float>(norm(cc - sa.pos) / pg.cell_um);
                                    if (sc < gcost[nid]) {
                                        gcost[nid] = sc;
                                        parent[nid] = -1;
                                        start_anc[nid] = static_cast<int>(si);
                                        pq.push({sc + heur(xx, yy), static_cast<int>(nid)});
                                    }
                                }
                            }
                        }

                        static constexpr int kDx8[8] = {1, 1, 0, -1, -1, -1, 0, 1};
                        static constexpr int kDy8[8] = {0, 1, 1, 1, 0, -1, -1, -1};
                        static constexpr float kStep8[8] = {1.0f, 1.41421356f, 1.0f, 1.41421356f,
                                                            1.0f, 1.41421356f, 1.0f, 1.41421356f};
                        int expansions = 0;
                        int found_goal = -1;
                        if (!pq.empty()) ++stats.searches;
                        while (!pq.empty() && expansions < 32000) {
                            if ((expansions & 63) == 0 && stopped()) break;
                            const auto [f, cur] = pq.top();
                            pq.pop();
                            (void)f;
                            const std::size_t u = static_cast<std::size_t>(cur);
                            if (closed[u]) continue;
                            closed[u] = 1;
                            ++expansions;
                            if (goal_anc[u] >= 0) {
                                found_goal = cur;
                                break;
                            }
                            const int lb = (u >= n2d) ? 1 : 0;
                            const std::size_t c2d = u - static_cast<std::size_t>(lb) * n2d;
                            const int cx = static_cast<int>(c2d % static_cast<std::size_t>(nx));
                            const int cy = static_cast<int>(c2d / static_cast<std::size_t>(nx));
                            const Vec2 cp = pg.cell_center(cx, cy);
                            for (int d = 0; d < 8; ++d) {
                                const int xx = cx + kDx8[d], yy = cy + kDy8[d];
                                if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                                const std::size_t v = static_cast<std::size_t>(lb) * n2d + pg.cidx(xx, yy);
                                if (closed[v]) continue;
                                const float ng = gcost[u] + kStep8[d];
                                if (ng >= gcost[v]) continue;
                                if (!seg_legal_cached(ni, lyr[lb], cp, pg.cell_center(xx, yy), w,
                                                      fsegs2[lb], fvias2[lb]))
                                    continue;
                                gcost[v] = ng;
                                parent[v] = cur;
                                start_anc[v] = start_anc[u];
                                pq.push({ng + heur(xx, yy), static_cast<int>(v)});
                            }
                            // Layer transition via between F.Cu and B.Cu (Thread #8: verified spanning padstack).
                            const std::size_t v_other = static_cast<std::size_t>(1 - lb) * n2d + c2d;
                            if (!closed[v_other] && gcost[u] + 16.0f < gcost[v_other]) {
                                if (via_ok[c2d] < 0) via_ok[c2d] = via_pos_legal(ni, two_via_ps, cp) ? 1 : 0;
                                if (via_ok[c2d] == 1) {
                                    gcost[v_other] = gcost[u] + 16.0f;
                                    parent[v_other] = cur;
                                    start_anc[v_other] = start_anc[u];
                                    pq.push({gcost[v_other] + heur(cx, cy), static_cast<int>(v_other)});
                                }
                            }
                        }
                        stats.expansions += expansions;
                        if (stopped()) return false;

                        if (found_goal < 0) continue;
                        const LAnchor& sa = srcs[static_cast<std::size_t>(start_anc[static_cast<std::size_t>(found_goal)])];
                        const LAnchor& ta = tgts[static_cast<std::size_t>(goal_anc[static_cast<std::size_t>(found_goal)])];
                        std::vector<int> chain;
                        for (int c = found_goal; c >= 0; c = parent[static_cast<std::size_t>(c)]) chain.push_back(c);
                        std::reverse(chain.begin(), chain.end());

                        std::vector<RoutedVia> nv;
                        if (sa.need_via) nv.push_back({two_via_ps, sa.pos});
                        if (ta.need_via) nv.push_back({two_via_ps, ta.pos});
                        std::vector<RoutedWire> nw;
                        int cur_lb = (static_cast<std::size_t>(chain.front()) >= n2d) ? 1 : 0;
                        std::vector<Vec2> run_pts = {sa.pos};
                        for (std::size_t idx_c = 0; idx_c < chain.size(); ++idx_c) {
                            const std::size_t u = static_cast<std::size_t>(chain[idx_c]);
                            const int lb = (u >= n2d) ? 1 : 0;
                            const std::size_t c2d = u - static_cast<std::size_t>(lb) * n2d;
                            const Vec2 pt = pg.cell_center(static_cast<int>(c2d % static_cast<std::size_t>(nx)),
                                                           static_cast<int>(c2d / static_cast<std::size_t>(nx)));
                            if (lb != cur_lb) {
                                simplify_polyline(run_pts);
                                if (run_pts.size() >= 2) nw.push_back({lyr[cur_lb], w, std::move(run_pts)});
                                nv.push_back({two_via_ps, pt});
                                cur_lb = lb;
                                run_pts = {pt};
                            } else {
                                run_pts.push_back(pt);
                            }
                        }
                        run_pts.push_back(ta.pos);
                        simplify_polyline(run_pts);
                        if (run_pts.size() >= 2) nw.push_back({lyr[cur_lb], w, std::move(run_pts)});
                        if (try_commit_verified(nv, nw)) return true;
                    }
                    return false;
                };

                bool ok = try_direct_cross_layer_stitch(nc, rt, main_root, active_root_set, /*allow_same_net_smd=*/false);
                if (!ok) {
                    for (int rl : route_layers) {
                        const double step_w = stepped_bridge_width_for_layer(rl);
                        if (step_w > bridge_w + 1e-3 && try_layer_track_bridge(nc, rt, active_root_set, rl, step_w)) {
                            ok = true;
                            break;
                        }
                        if (try_layer_track_bridge(nc, rt, active_root_set, rl, bridge_w)) {
                            ok = true;
                            break;
                        }
                        if (narrow_w + 1e-3 < bridge_w && try_layer_track_bridge(nc, rt, active_root_set, rl, narrow_w)) {
                            ok = true;
                            break;
                        }
                    }
                }
                if (!ok) {
                    if (try_two_layer_bridge(nc, rt, bridge_w) ||
                        (narrow_w + 1e-3 < bridge_w && try_two_layer_bridge(nc, rt, narrow_w))) {
                        ok = true;
                    }
                }
                if (!ok) {
                    // Last-resort cross-layer stitch allowing via-in-same-net-SMD-pad (e.g. QFN thermal
                    // ground pads directly above an opposing-layer ground pour, even on 1-plane 2L boards).
                    ok = try_direct_cross_layer_stitch(nc, rt, main_root, active_root_set, /*allow_same_net_smd=*/true);
                }
                if (ok) {
                    merged_any = true;
                    break;  // rebuild connectivity & continue
                }
                failed_roots.insert(rt);
            }
            if (!merged_any) break;
        }

        // Final connectivity recount after stitching.
        nc = build_connectivity();
        const std::vector<int> final_roots = active_component_roots(nc);
        const int remaining = std::max(0, static_cast<int>(final_roots.size()) - 1);
        const int stitched = std::max(0, initial_disconnected - remaining);

        report.islands_detected += initial_disconnected;
        report.islands_stitched += stitched;
        report.islands_remaining += remaining;

        // Record per-zone accounting (on the primary zone of this net, plus per-zone island counts).
        for (std::size_t r = 0; r < zidxs.size(); ++r) {
            PlannedPlaneZone& pz = report.zones[zidxs[r]];
            if (r == 0) {
                pz.islands_detected = initial_disconnected;
                pz.islands_stitched = stitched;
                pz.islands_remaining = remaining;
            } else {
                const int z_isl = std::max(0, static_cast<int>(rasters[r].island_cells.size()) - 1);
                pz.islands_detected = z_isl;
                pz.islands_stitched = std::min(z_isl, stitched);
                pz.islands_remaining = remaining;
            }
        }

        if (remaining > 0) {
            NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
            if (nr.connections == 0) {
                nr.connections = remaining;
                nr.connections_routed = 0;
                res.connections += remaining;
                res.nets_to_route += 1;
            } else if (nr.connections - nr.connections_routed < remaining) {
                const int extra = remaining - (nr.connections - nr.connections_routed);
                nr.connections += extra;
                res.connections += extra;
            }
            const std::string msg = "power plane pour for net '" + bn.name + "' has " + std::to_string(remaining) +
                                    " unbridged disconnected copper island(s)";
            nr.issues.push_back(msg);
            report.notes.push_back(msg);
        } else if (stitched > 0) {
            // Thread #12: reconcile previously failed fanout counts & stale failure reasons once
            // bridge stitching achieves full copper connectivity across all on-board pads.
            NetRoute& nr = res.nets[static_cast<std::size_t>(ni)];
            if (nr.connections > 0 && nr.connections_routed < nr.connections) {
                nr.connections_routed = nr.connections;
                nr.issues.clear();
                nr.explain.clear();
            }
        }
    }

    // P2-7: Safe 2-layer auto outer-pour coverage & 0-island guarantee.
    for (const auto& pz : report.zones) {
        if (!pz.auto_outer_pour) continue;
        if (pz.surviving_coverage < 0.25 || pz.islands_remaining > 0) {
            report.auto_outer_rollback = true;
            std::ostringstream ss;
            ss.imbue(std::locale::classic());
            ss << "auto-planes (2-layer): rolling back automatic " << pz.layer_name << " " << pz.net_name
               << " pour (coverage=" << static_cast<int>(std::llround(pz.surviving_coverage * 100.0))
               << "%, unbridged_islands=" << pz.islands_remaining << ")";
            report.notes.push_back(ss.str());
        }
    }
    return stats;
}

}  // namespace kr

namespace kr::zone {
std::size_t protect_spokes(kr::Board& routing, const Board& trial) {
    std::vector<Keepout> lanes;
    for (const auto& r : compute_thermal_spoke_corridors(trial)) {
        if (r.needs_solid) continue;
        const auto& z = *std::find_if(trial.zones.begin(), trial.zones.end(),
                                      [&](const auto& plane) { return plane.id == r.zone; });
        const auto layer = std::find(trial.layers.begin(), trial.layers.end(), z.layer);
        const int index = layer == trial.layers.end() ? routing.layer_index(z.layer)
                                                      : static_cast<int>(layer - trial.layers.begin());
        const int net = routing.net_index(z.net);
        if (net < 0 || index < 0 || index >= static_cast<int>(routing.layers.size()))
            throw std::invalid_argument("The thermal zone has no matching routing net or layer.");
        for (const auto& lane : r.lanes) {
            std::vector<Vec2> points;
            for (const auto& v : lane) points.push_back({v.x / 1000.0, v.y / -1000.0});
            // Reserve enough copper beyond the gap to survive neck removal.
            const Vec2 along = points[1] - points[0];
            const Vec2 extension = along * (z.min_thickness_nm / (1000.0 * norm(along)));
            points[1] = points[1] + extension;
            points[2] = points[2] + extension;
            Keepout keep;
            keep.layer = index;
            keep.allowed_net = net;
            keep.shape = kr::Shape::polygon(std::move(points));
            keep.name = "Thermal spoke " + r.pad;
            lanes.push_back(std::move(keep));
        }
    }
    routing.keepouts.insert(routing.keepouts.end(), lanes.begin(), lanes.end());
    return lanes.size();
}

PlacementTrial placement_trial(kr::Board routing, const RouterOptions& options, long long budget,
                               const KiCadPcb& placed, const KiCadDesignRules& rules) {
    protect_spokes(routing, trial_board(placed, rules));
    return run_placement_trial(routing, options, budget);
}
} // namespace kr::zone
