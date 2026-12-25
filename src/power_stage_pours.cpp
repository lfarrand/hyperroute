// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/power_stage_pours.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/power_planes.hpp"
#include "kr/router.hpp"

namespace kr {
namespace {

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string canonical_leaf_upper(std::string_view net_name) {
    std::size_t slash = net_name.rfind('/');
    std::string_view leaf = (slash != std::string_view::npos && slash + 1 < net_name.size())
                                ? net_name.substr(slash + 1)
                                : net_name;
    while (!leaf.empty() && std::isspace(static_cast<unsigned char>(leaf.front()))) leaf.remove_prefix(1);
    while (!leaf.empty() && std::isspace(static_cast<unsigned char>(leaf.back()))) leaf.remove_suffix(1);
    return to_upper_ascii(leaf);
}

bool ref_has_prefix(std::string_view ref, char prefix) {
    if (ref.size() < 2) return false;
    const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(ref[0])));
    return c0 == prefix && std::isdigit(static_cast<unsigned char>(ref[1])) != 0;
}

bool is_switch_node_name(std::string_view net_name) {
    const std::string up = canonical_leaf_upper(net_name);
    if (up.empty()) return false;
    if (up == "SW" || up == "LX" || up == "PH" || up == "PHASE" || up == "VSW") return true;
    if (up.size() >= 3 && up.rfind("SW", 0) == 0 &&
        (up[2] == '_' || std::isdigit(static_cast<unsigned char>(up[2])))) {
        return true;
    }
    if (up.size() >= 3 && up.compare(up.size() - 3, 3, "_SW") == 0) return true;
    if (up.size() >= 6 && up.rfind("PHASE_", 0) == 0) return true;
    return false;
}

bool is_input_bus_name(std::string_view net_name) {
    const std::string up = canonical_leaf_upper(net_name);
    if (up.empty()) return false;
    static constexpr std::array<std::string_view, 7> kExact = {
        "VIN", "PVIN", "VBUS", "VBAT", "V_IN", "IN", "SUPPLY"};
    for (std::string_view tok : kExact) {
        if (up == tok) return true;
    }
    if (up.rfind("VIN_", 0) == 0 || up.rfind("PVIN_", 0) == 0) return true;
    if (up.size() >= 4 && up.compare(up.size() - 4, 4, "_VIN") == 0) return true;
    return false;
}

std::string pad_identifier(const Pad& pad) {
    return pad.ref + "-" + pad.pin;
}

bool pad_touches_layer(const Pad& pad, int layer_idx) {
    for (const auto& cs : pad.copper) {
        if (cs.layer == -1 || cs.layer == layer_idx) return true;
    }
    return false;
}

Box pad_copper_bbox_on_layers(const Pad& pad, const std::vector<int>& layers) {
    Box bb;
    for (const auto& cs : pad.copper) {
        bool match = (cs.layer == -1);
        if (!match) {
            for (int li : layers) {
                if (cs.layer == li) {
                    match = true;
                    break;
                }
            }
        }
        if (match) bb.add(cs.shape.bbox());
    }
    if (bb.empty()) {
        for (const auto& cs : pad.copper) bb.add(cs.shape.bbox());
    }
    if (bb.empty()) {
        bb.add(Vec2{pad.pos.x - 150.0, pad.pos.y - 150.0});
        bb.add(Vec2{pad.pos.x + 150.0, pad.pos.y + 150.0});
    }
    return bb;
}

double poly_signed_area_um2(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % poly.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * area2;
}

std::vector<Vec2> extract_outer_rectilinear_loop(
    const std::vector<std::uint8_t>& mask,
    int nx,
    int ny,
    double x0,
    double y0,
    double dx,
    double dy) {
    struct GridPt {
        int x = 0;
        int y = 0;
        bool operator<(const GridPt& o) const {
            return x != o.x ? x < o.x : y < o.y;
        }
        bool operator==(const GridPt& o) const = default;
    };

    std::vector<std::uint8_t> clean = mask;
    for (int pass = 0; pass < 4; ++pass) {
        bool changed = false;
        for (int gy = 0; gy + 1 < ny; ++gy) {
            for (int gx = 0; gx + 1 < nx; ++gx) {
                const std::size_t i00 = static_cast<std::size_t>(gy * nx + gx);
                const std::size_t i10 = static_cast<std::size_t>(gy * nx + gx + 1);
                const std::size_t i01 = static_cast<std::size_t>((gy + 1) * nx + gx);
                const std::size_t i11 = static_cast<std::size_t>((gy + 1) * nx + gx + 1);
                if (clean[i00] && clean[i11] && !clean[i10] && !clean[i01]) {
                    clean[i10] = 1;
                    changed = true;
                } else if (clean[i10] && clean[i01] && !clean[i00] && !clean[i11]) {
                    clean[i00] = 1;
                    changed = true;
                }
            }
        }
        if (!changed) break;
    }

    auto cat = [&](int gx, int gy) -> bool {
        if (gx < 0 || gy < 0 || gx >= nx || gy >= ny) return false;
        return clean[static_cast<std::size_t>(gy * nx + gx)] != 0;
    };

    std::map<GridPt, std::vector<GridPt>> edges;
    for (int gy = 0; gy < ny; ++gy) {
        for (int gx = 0; gx < nx; ++gx) {
            if (!cat(gx, gy)) continue;
            if (!cat(gx, gy - 1)) edges[{gx, gy}].push_back({gx + 1, gy});
            if (!cat(gx + 1, gy)) edges[{gx + 1, gy}].push_back({gx + 1, gy + 1});
            if (!cat(gx, gy + 1)) edges[{gx + 1, gy + 1}].push_back({gx, gy + 1});
            if (!cat(gx - 1, gy)) edges[{gx, gy + 1}].push_back({gx, gy});
        }
    }
    if (edges.empty()) return {};

    std::vector<Vec2> best_poly;
    double best_area = 0.0;
    while (!edges.empty()) {
        GridPt start = edges.begin()->first;
        GridPt cur = start;
        std::vector<GridPt> loop;
        while (true) {
            auto it = edges.find(cur);
            if (it == edges.end() || it->second.empty()) break;
            GridPt nxt = it->second.back();
            it->second.pop_back();
            if (it->second.empty()) edges.erase(it);
            loop.push_back(cur);
            cur = nxt;
            if (cur == start) break;
        }
        if (loop.size() < 4) continue;
        std::vector<Vec2> poly;
        poly.reserve(loop.size());
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const GridPt& prev = loop[(i + loop.size() - 1) % loop.size()];
            const GridPt& p = loop[i];
            const GridPt& nxt = loop[(i + 1) % loop.size()];
            const int dx1 = p.x - prev.x;
            const int dy1 = p.y - prev.y;
            const int dx2 = nxt.x - p.x;
            const int dy2 = nxt.y - p.y;
            if (dx1 * dy2 - dy1 * dx2 != 0) {
                poly.push_back({x0 + p.x * dx, y0 + p.y * dy});
            }
        }
        const double area = poly_signed_area_um2(poly);
        if (area > best_area) {
            best_area = area;
            best_poly = std::move(poly);
        }
    }
    return best_poly;
}

std::vector<Vec2> inset_board_outline(const Board& board, double inset_um) {
    if (board.boundaries.empty()) return {};
    const Box bb = board.outline_bbox();
    if (bb.empty()) return {};
    if (bb.x1 - bb.x0 <= 2.0 * inset_um || bb.y1 - bb.y0 <= 2.0 * inset_um) return {};

    bool is_rect = (board.boundaries.size() == 1 && board.boundaries[0].size() == 4 && board.cutouts.empty());
    if (is_rect) {
        for (const Vec2& p : board.boundaries[0]) {
            const bool on_x = (std::abs(p.x - bb.x0) <= 1.0 || std::abs(p.x - bb.x1) <= 1.0);
            const bool on_y = (std::abs(p.y - bb.y0) <= 1.0 || std::abs(p.y - bb.y1) <= 1.0);
            if (!on_x || !on_y) {
                is_rect = false;
                break;
            }
        }
    }
    if (is_rect) {
        return {
            {bb.x0 + inset_um, bb.y0 + inset_um},
            {bb.x1 - inset_um, bb.y0 + inset_um},
            {bb.x1 - inset_um, bb.y1 - inset_um},
            {bb.x0 + inset_um, bb.y1 - inset_um}
        };
    }

    const double span_x = bb.x1 - bb.x0;
    const double span_y = bb.y1 - bb.y0;
    const double cell = std::max(100.0, std::sqrt((span_x * span_y) / 16000.0));
    const int nx = std::max(2, static_cast<int>(std::ceil(span_x / cell)));
    const int ny = std::max(2, static_cast<int>(std::ceil(span_y / cell)));
    const double dx = span_x / nx;
    const double dy = span_y / ny;

    std::vector<std::uint8_t> mask(static_cast<std::size_t>(nx * ny), 0);
    for (int gy = 0; gy < ny; ++gy) {
        const double cy = bb.y0 + (gy + 0.5) * dy;
        for (int gx = 0; gx < nx; ++gx) {
            const double cx = bb.x0 + (gx + 0.5) * dx;
            const Vec2 pt{cx, cy};
            if (board.inside_outline(pt) && board.dist_to_outline(pt) >= inset_um) {
                mask[static_cast<std::size_t>(gy * nx + gx)] = 1;
            }
        }
    }
    return extract_outer_rectilinear_loop(mask, nx, ny, bb.x0, bb.y0, dx, dy);
}

struct PlacedBridgeShape {
    int net = -1;
    int priority = 0;
    std::vector<int> layers;
    Shape shape;
};

bool layers_overlap(const std::vector<int>& a, const std::vector<int>& b) {
    for (int la : a) {
        for (int lb : b) {
            if (la == lb) return true;
        }
    }
    return false;
}

std::vector<Vec2> build_terminal_bridge_outline(
    const Board& board,
    int net_idx,
    const std::vector<int>& layer_indices,
    const std::vector<int>& pad_indices,
    double clearance_um,
    double pad_margin_um,
    double min_neck_um,
    double edge_inset_um,
    double margin_um,
    const std::vector<PlacedBridgeShape>& placed_higher_or_equal,
    int member_priority) {
    if (pad_indices.empty() || layer_indices.empty() || board.boundaries.empty()) return {};

    const Box board_bb = board.outline_bbox();
    Box req_bb;
    std::vector<Box> pad_boxes;
    pad_boxes.reserve(pad_indices.size());
    for (int pi : pad_indices) {
        const Box pb = pad_copper_bbox_on_layers(board.pads[static_cast<std::size_t>(pi)], layer_indices);
        pad_boxes.push_back(pb);
        req_bb.add(pb);
    }
    if (req_bb.empty()) return {};

    const double inflate = std::max(pad_margin_um + 1500.0, 2000.0);
    Box grid_bb;
    grid_bb.x0 = std::max(board_bb.x0 + edge_inset_um, req_bb.x0 - inflate);
    grid_bb.y0 = std::max(board_bb.y0 + edge_inset_um, req_bb.y0 - inflate);
    grid_bb.x1 = std::min(board_bb.x1 - edge_inset_um, req_bb.x1 + inflate);
    grid_bb.y1 = std::min(board_bb.y1 - edge_inset_um, req_bb.y1 + inflate);
    if (grid_bb.x1 <= grid_bb.x0 + 50.0 || grid_bb.y1 <= grid_bb.y0 + 50.0) return {};

    const double span_x = grid_bb.x1 - grid_bb.x0;
    const double span_y = grid_bb.y1 - grid_bb.y0;
    double cell_um = 100.0;
    if ((span_x / cell_um) * (span_y / cell_um) > 25000.0) {
        cell_um = std::ceil(std::sqrt((span_x * span_y) / 25000.0) / 10.0) * 10.0;
    }
    const int nx = std::max(2, static_cast<int>(std::ceil(span_x / cell_um)));
    const int ny = std::max(2, static_cast<int>(std::ceil(span_y / cell_um)));
    const std::size_t ncells = static_cast<std::size_t>(nx * ny);

    const double clr_guard = clearance_um + margin_um + 0.5 * cell_um;
    struct ForeignObs {
        Shape shape;
        Box inflated_bb;
    };
    std::vector<ForeignObs> obstacles;
    const Box query_bb = grid_bb.inflated(clr_guard + 50.0);
    for (const Pad& pad : board.pads) {
        if (pad.net == net_idx) continue;
        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
        for (const auto& cs : pad.copper) {
            bool on_any = (cs.layer == -1);
            if (!on_any) {
                for (int li : layer_indices) {
                    if (cs.layer == li) {
                        on_any = true;
                        break;
                    }
                }
            }
            if (!on_any) continue;
            const Box cbb = cs.shape.bbox();
            if (cbb.x1 + clr_guard < query_bb.x0 || query_bb.x1 < cbb.x0 - clr_guard ||
                cbb.y1 + clr_guard < query_bb.y0 || query_bb.y1 < cbb.y0 - clr_guard) {
                continue;
            }
            obstacles.push_back({cs.shape, cbb.inflated(clr_guard)});
        }
    }
    for (const auto& pb : placed_higher_or_equal) {
        if (pb.net == net_idx || pb.priority < member_priority) continue;
        if (!layers_overlap(pb.layers, layer_indices)) continue;
        const Box pbb = pb.shape.bbox();
        if (pbb.x1 + clr_guard < query_bb.x0 || query_bb.x1 < pbb.x0 - clr_guard ||
            pbb.y1 + clr_guard < query_bb.y0 || query_bb.y1 < pbb.y0 - clr_guard) {
            continue;
        }
        obstacles.push_back({pb.shape, pbb.inflated(clr_guard)});
    }

    std::vector<std::uint8_t> free_mask(ncells, 0);
    for (int gy = 0; gy < ny; ++gy) {
        const double cy = grid_bb.y0 + (gy + 0.5) * cell_um;
        for (int gx = 0; gx < nx; ++gx) {
            const double cx = grid_bb.x0 + (gx + 0.5) * cell_um;
            const Vec2 pt{cx, cy};
            if (!board.inside_outline(pt)) continue;
            if (board.dist_to_outline(pt) < edge_inset_um) continue;
            bool blocked = false;
            for (const auto& obs : obstacles) {
                if (cx < obs.inflated_bb.x0 || cx > obs.inflated_bb.x1 ||
                    cy < obs.inflated_bb.y0 || cy > obs.inflated_bb.y1) {
                    continue;
                }
                if (dist_point_shape(pt, obs.shape) < clr_guard) {
                    blocked = true;
                    break;
                }
            }
            if (!blocked) free_mask[static_cast<std::size_t>(gy * nx + gx)] = 1;
        }
    }

    std::vector<std::uint8_t> poly_mask(ncells, 0);
    std::vector<int> seed_cells;
    std::vector<std::vector<int>> pad_cell_sets;
    seed_cells.reserve(pad_indices.size());
    pad_cell_sets.reserve(pad_indices.size());
    for (std::size_t k = 0; k < pad_indices.size(); ++k) {
        const Box pb = pad_boxes[k].inflated(pad_margin_um);
        const Vec2 center = board.pads[static_cast<std::size_t>(pad_indices[k])].pos;
        const int gx0 = std::max(0, static_cast<int>(std::floor((pb.x0 - grid_bb.x0) / cell_um)));
        const int gx1 = std::min(nx - 1, static_cast<int>(std::ceil((pb.x1 - grid_bb.x0) / cell_um)));
        const int gy0 = std::max(0, static_cast<int>(std::floor((pb.y0 - grid_bb.y0) / cell_um)));
        const int gy1 = std::min(ny - 1, static_cast<int>(std::ceil((pb.y1 - grid_bb.y0) / cell_um)));
        int best_cell = -1;
        double best_d2 = std::numeric_limits<double>::infinity();
        std::vector<int> pcells;
        for (int gy = gy0; gy <= gy1; ++gy) {
            const double cy = grid_bb.y0 + (gy + 0.5) * cell_um;
            for (int gx = gx0; gx <= gx1; ++gx) {
                const int idx = gy * nx + gx;
                if (!free_mask[static_cast<std::size_t>(idx)]) continue;
                pcells.push_back(idx);
                const double cx = grid_bb.x0 + (gx + 0.5) * cell_um;
                const double d2 = (cx - center.x) * (cx - center.x) + (cy - center.y) * (cy - center.y);
                if (d2 < best_d2 - 1e-6) {
                    best_d2 = d2;
                    best_cell = idx;
                }
            }
        }
        if (best_cell >= 0) {
            seed_cells.push_back(best_cell);
            pad_cell_sets.push_back(std::move(pcells));
        }
    }
    if (seed_cells.empty()) return {};
    for (int idx : pad_cell_sets[0]) poly_mask[static_cast<std::size_t>(idx)] = 1;

    const int dilate_r = std::max(1, static_cast<int>(std::ceil(std::max(0.5 * min_neck_um, pad_margin_um) / cell_um)));
    auto stamp_disk = [&](int cx_i, int cy_i) {
        const int r2 = dilate_r * dilate_r;
        for (int dy = -dilate_r; dy <= dilate_r; ++dy) {
            const int ny_i = cy_i + dy;
            if (ny_i < 0 || ny_i >= ny) continue;
            for (int dx = -dilate_r; dx <= dilate_r; ++dx) {
                const int nx_i = cx_i + dx;
                if (nx_i < 0 || nx_i >= nx) continue;
                if (dx * dx + dy * dy <= r2) {
                    const std::size_t idx = static_cast<std::size_t>(ny_i * nx + nx_i);
                    if (free_mask[idx]) poly_mask[idx] = 1;
                }
            }
        }
    };

    static constexpr std::array<std::pair<int, int>, 4> kDirs4 = {{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    for (std::size_t si = 1; si < seed_cells.size(); ++si) {
        std::vector<int> prev(ncells, -1);
        std::vector<std::uint8_t> vis(ncells, 0);
        std::queue<int> q;
        for (std::size_t idx = 0; idx < ncells; ++idx) {
            if (poly_mask[idx]) {
                vis[idx] = 1;
                q.push(static_cast<int>(idx));
            }
        }
        const int target = seed_cells[si];
        bool reached = (vis[static_cast<std::size_t>(target)] != 0);
        while (!q.empty() && !reached) {
            const int cur = q.front();
            q.pop();
            const int gx = cur % nx;
            const int gy = cur / nx;
            for (const auto& [ddx, ddy] : kDirs4) {
                const int ngx = gx + ddx;
                const int ngy = gy + ddy;
                if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
                const int nxt = ngy * nx + ngx;
                const std::size_t nxt_u = static_cast<std::size_t>(nxt);
                if (vis[nxt_u] || !free_mask[nxt_u]) continue;
                vis[nxt_u] = 1;
                prev[nxt_u] = cur;
                if (nxt == target) {
                    reached = true;
                    break;
                }
                q.push(nxt);
            }
        }
        if (reached) {
            int cur = target;
            while (cur >= 0) {
                stamp_disk(cur % nx, cur / nx);
                cur = prev[static_cast<std::size_t>(cur)];
            }
            for (int idx : pad_cell_sets[si]) poly_mask[static_cast<std::size_t>(idx)] = 1;
        }
    }

    // Close free-only enclosed pockets and keep the primary component.
    std::vector<std::uint8_t> ext(ncells, 0);
    std::queue<int> eq;
    for (int gx = 0; gx < nx; ++gx) {
        for (int gy : {0, ny - 1}) {
            const int idx = gy * nx + gx;
            if (!poly_mask[static_cast<std::size_t>(idx)]) {
                ext[static_cast<std::size_t>(idx)] = 1;
                eq.push(idx);
            }
        }
    }
    for (int gy = 0; gy < ny; ++gy) {
        for (int gx : {0, nx - 1}) {
            const int idx = gy * nx + gx;
            if (!poly_mask[static_cast<std::size_t>(idx)] && !ext[static_cast<std::size_t>(idx)]) {
                ext[static_cast<std::size_t>(idx)] = 1;
                eq.push(idx);
            }
        }
    }
    while (!eq.empty()) {
        const int cur = eq.front();
        eq.pop();
        const int gx = cur % nx;
        const int gy = cur / nx;
        for (const auto& [ddx, ddy] : kDirs4) {
            const int ngx = gx + ddx;
            const int ngy = gy + ddy;
            if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
            const int nxt = ngy * nx + ngx;
            const std::size_t nxt_u = static_cast<std::size_t>(nxt);
            if (ext[nxt_u] || poly_mask[nxt_u]) continue;
            ext[nxt_u] = 1;
            eq.push(nxt);
        }
    }
    for (std::size_t idx = 0; idx < ncells; ++idx) {
        if (!poly_mask[idx] && !ext[idx] && free_mask[idx]) poly_mask[idx] = 1;
    }

    std::vector<std::uint8_t> keep(ncells, 0);
    std::queue<int> kq;
    if (poly_mask[static_cast<std::size_t>(seed_cells[0])]) {
        keep[static_cast<std::size_t>(seed_cells[0])] = 1;
        kq.push(seed_cells[0]);
    }
    while (!kq.empty()) {
        const int cur = kq.front();
        kq.pop();
        const int gx = cur % nx;
        const int gy = cur / nx;
        for (const auto& [ddx, ddy] : kDirs4) {
            const int ngx = gx + ddx;
            const int ngy = gy + ddy;
            if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
            const int nxt = ngy * nx + ngx;
            const std::size_t nxt_u = static_cast<std::size_t>(nxt);
            if (!poly_mask[nxt_u] || keep[nxt_u]) continue;
            keep[nxt_u] = 1;
            kq.push(nxt);
        }
    }
    return extract_outer_rectilinear_loop(keep, nx, ny, grid_bb.x0, grid_bb.y0, cell_um, cell_um);
}

PowerStageTransferCluster build_transfer_cluster(
    const Board& board,
    const RouterOptions& opt,
    const KiCadStackup& stackup,
    const std::string& family_id,
    int net_idx,
    const std::string& source_zone_name,
    const std::string& primary_layer_name,
    const std::vector<Vec2>& source_outline_dsn,
    const std::vector<Vec2>& target_outline_dsn,
    const ParallelTransferSpec& pt,
    int anchor_pad_idx,
    double clearance_um) {
    PowerStageTransferCluster cl;
    cl.family_id = family_id;
    cl.net = net_idx;
    cl.net_name = board.nets[static_cast<std::size_t>(net_idx)].name;
    cl.source_zone_name = source_zone_name;
    cl.target_zone_name = pt.target_zone_name;
    cl.anchor_pad = pt.anchor_pad;
    cl.target_layers = pt.target_layers;
    cl.declared_current_a = pt.declared_current_a;
    cl.via_diameter_um = pt.via_diameter_um;
    cl.via_drill_um = pt.via_drill_um;

    const std::string dest_layer = pt.target_layers.empty() ? primary_layer_name : pt.target_layers.back();
    const ViaBarrelSpec barrel =
        make_via_barrel_spec(stackup, primary_layer_name, dest_layer, pt.via_drill_um, pt.via_plating_um);
    CurrentSizingConfig cfg;
    cfg.delta_t_c = pt.temp_rise_c > 0.0 ? pt.temp_rise_c : opt.temp_rise_c;
    const ViaBarrelAmpacityResult single = via_barrel_ampacity_a(barrel, cfg);
    if (single.resolved) cl.ipc_per_via_ampacity_a = single.ampacity_a;

    int ipc_vias = 0;
    if (pt.declared_current_a > 0.0) {
        const ViaCountResult vc = required_via_count(pt.declared_current_a, barrel, cfg, pt.parallel_sharing_factor);
        if (vc.resolved) {
            ipc_vias = vc.required_vias;
        } else {
            cl.notes.push_back("transfer cluster IPC-2152 unresolved: " + vc.unresolved_reason);
        }
    }
    cl.required_vias = std::max(pt.min_vias, ipc_vias);
    if (cl.required_vias <= 0) cl.required_vias = 1;

    if (anchor_pad_idx < 0 || static_cast<std::size_t>(anchor_pad_idx) >= board.pads.size() ||
        source_outline_dsn.size() < 3 || target_outline_dsn.size() < 3) {
        cl.notes.push_back("transfer cluster: missing anchor pad or zone overlap outline");
        return cl;
    }

    const Pad& apad = board.pads[static_cast<std::size_t>(anchor_pad_idx)];
    const int primary_li = board.layer_index(primary_layer_name);
    const Box apad_bb = pad_copper_bbox_on_layers(
        apad, primary_li >= 0 ? std::vector<int>{primary_li} : std::vector<int>{0});
    const double via_r = 0.5 * pt.via_diameter_um;
    const double drill_r = 0.5 * pt.via_drill_um;
    const double zone_inset = via_r + 60.0;
    const double edge_inset = std::max(opt.edge_clearance_um, 250.0) + via_r + opt.clearance_margin_um;
    const double min_pitch = std::max({
        pt.via_pitch_um,
        pt.via_diameter_um + clearance_um + opt.clearance_margin_um,
        pt.via_drill_um + opt.hole_to_hole_um + opt.clearance_margin_um + 20.0
    });
    const double pad_clr = clearance_um + opt.clearance_margin_um + via_r;
    auto hole_clr = [&](int net) { return opt.hole_gap(net == net_idx) + opt.clearance_margin_um + drill_r; };

    Box sbb, tbb;
    for (const Vec2& p : source_outline_dsn) sbb.add(p);
    for (const Vec2& p : target_outline_dsn) tbb.add(p);
    const double search_r = std::max(4500.0, static_cast<double>(cl.required_vias) * min_pitch);
    Box cbb;
    cbb.x0 = std::max({sbb.x0 + zone_inset, tbb.x0 + zone_inset, apad_bb.x0 - search_r});
    cbb.y0 = std::max({sbb.y0 + zone_inset, tbb.y0 + zone_inset, apad_bb.y0 - search_r});
    cbb.x1 = std::min({sbb.x1 - zone_inset, tbb.x1 - zone_inset, apad_bb.x1 + search_r});
    cbb.y1 = std::min({sbb.y1 - zone_inset, tbb.y1 - zone_inset, apad_bb.y1 + search_r});
    if (cbb.x1 < cbb.x0 || cbb.y1 < cbb.y0) {
        cl.notes.push_back("transfer cluster: no interior overlap box near " + pt.anchor_pad);
        return cl;
    }

    auto point_in_inset = [](Vec2 pt_c, const std::vector<Vec2>& poly, double inset) -> bool {
        return point_in_polygon(pt_c, poly) && dist_point_polyline_closed(pt_c, poly) >= inset;
    };

    auto via_clear_of_board = [&](Vec2 cand, bool allow_over_anchor_pad) -> bool {
        if (!point_in_inset(cand, source_outline_dsn, zone_inset)) return false;
        if (!point_in_inset(cand, target_outline_dsn, zone_inset)) return false;
        if (!board.inside_outline(cand) || board.dist_to_outline(cand) < edge_inset) return false;
        if (!allow_over_anchor_pad) {
            const Box guard = apad_bb.inflated(via_r + 120.0);
            if (cand.x >= guard.x0 && cand.x <= guard.x1 && cand.y >= guard.y0 && cand.y <= guard.y1) {
                return false;
            }
        }
        for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
            const Pad& op = board.pads[pi];
            if (board.pad_place(op) != PadPlace::OnBoard) continue;
            if (op.net != net_idx) {
                for (const auto& cs : op.copper) {
                    if (dist_point_shape(cand, cs.shape) < pad_clr) return false;
                }
            } else if (op.on_layer(0) && op.on_layer(static_cast<int>(board.layers.size()) - 1)) {
                // Through-hole same-net pad drill guard.
                if (norm(cand - op.pos) < hole_clr(op.net) + 200.0) return false;
            }
        }
        for (const auto& pc : board.pad_clearances) {
            for (const auto& h : pc.holes) {
                if (dist_point_shape(cand, h) < hole_clr(pc.net)) return false;
            }
        }
        return true;
    };

    struct Cand {
        Vec2 pos{};
        long long qd = 0;
        long long qx = 0;
        long long qy = 0;
    };

    auto collect_candidates = [&](bool allow_over_anchor_pad) {
        std::vector<Cand> cands;
        const double step = std::max(250.0, std::min(500.0, 0.5 * min_pitch));
        const int ncx = std::min(80, std::max(1, static_cast<int>(std::floor((cbb.x1 - cbb.x0) / step)) + 1));
        const int ncy = std::min(80, std::max(1, static_cast<int>(std::floor((cbb.y1 - cbb.y0) / step)) + 1));
        for (int iy = 0; iy < ncy; ++iy) {
            const double cy = cbb.y0 + static_cast<double>(iy) * step;
            if (cy > cbb.y1 + 1e-6) break;
            for (int ix = 0; ix < ncx; ++ix) {
                const double cx = cbb.x0 + static_cast<double>(ix) * step;
                if (cx > cbb.x1 + 1e-6) break;
                const Vec2 cand{cx, cy};
                if (!via_clear_of_board(cand, allow_over_anchor_pad)) continue;
                const double dx_a = std::max({apad_bb.x0 - cx, 0.0, cx - apad_bb.x1});
                const double dy_a = std::max({apad_bb.y0 - cy, 0.0, cy - apad_bb.y1});
                const double da = std::hypot(dx_a, dy_a);
                cands.push_back({
                    cand,
                    static_cast<long long>(std::llround(da * 10.0)),
                    static_cast<long long>(std::llround(cx * 10.0)),
                    static_cast<long long>(std::llround(cy * 10.0))
                });
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
            return std::tie(a.qd, a.qx, a.qy) < std::tie(b.qd, b.qx, b.qy);
        });
        return cands;
    };

    auto try_pick = [&](const std::vector<Cand>& cands) {
        for (const Cand& c : cands) {
            if (static_cast<int>(cl.via_positions_dsn.size()) >= cl.required_vias) break;
            bool ok = true;
            for (const Vec2& placed : cl.via_positions_dsn) {
                if (norm(c.pos - placed) < min_pitch - 1e-3) {
                    ok = false;
                    break;
                }
            }
            if (ok) cl.via_positions_dsn.push_back(c.pos);
        }
    };
    try_pick(collect_candidates(/*allow_over_anchor_pad=*/false));
    if (static_cast<int>(cl.via_positions_dsn.size()) < cl.required_vias) {
        try_pick(collect_candidates(/*allow_over_anchor_pad=*/true));
    }
    cl.placed_vias = static_cast<int>(cl.via_positions_dsn.size());
    return cl;
}

void edt_1d(const std::vector<double>& f, int n, std::vector<double>& out) {
    std::vector<int> v(static_cast<std::size_t>(n), 0);
    std::vector<double> z(static_cast<std::size_t>(n + 1), 0.0);
    int k = 0;
    v[0] = 0;
    z[0] = -std::numeric_limits<double>::infinity();
    z[1] = std::numeric_limits<double>::infinity();
    for (int q = 1; q < n; ++q) {
        double s = 0.0;
        while (true) {
            const int r = v[static_cast<std::size_t>(k)];
            s = ((f[static_cast<std::size_t>(q)] + static_cast<double>(q * q)) -
                 (f[static_cast<std::size_t>(r)] + static_cast<double>(r * r))) /
                static_cast<double>(2 * (q - r));
            if (s <= z[static_cast<std::size_t>(k)] && k > 0) {
                --k;
            } else {
                break;
            }
        }
        ++k;
        v[static_cast<std::size_t>(k)] = q;
        z[static_cast<std::size_t>(k)] = s;
        z[static_cast<std::size_t>(k + 1)] = std::numeric_limits<double>::infinity();
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[static_cast<std::size_t>(k + 1)] < static_cast<double>(q)) ++k;
        const int r = v[static_cast<std::size_t>(k)];
        const double dq = static_cast<double>(q - r);
        out[static_cast<std::size_t>(q)] = dq * dq + f[static_cast<std::size_t>(r)];
    }
}

const KiCadPad* find_kicad_pad(const KiCadPcb& pcb, std::string_view pin_id, std::string_view net_name) {
    const std::size_t sep = pin_id.find_last_of("-.:");
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= pin_id.size()) return nullptr;
    const std::string_view ref = pin_id.substr(0, sep);
    const std::string_view pin = pin_id.substr(sep + 1);
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != ref) continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_number != pin) continue;
            if (!net_name.empty() && pad.net_name != net_name) continue;
            return &pad;
        }
    }
    return nullptr;
}

Box kicad_pad_bbox_um(const KiCadPad& pad) {
    const double rad = pad.rotation_deg * (3.14159265358979323846 / 180.0);
    const double ca = std::abs(std::cos(rad));
    const double sa = std::abs(std::sin(rad));
    const double hx = 0.5 * (pad.size_um.x * ca + pad.size_um.y * sa);
    const double hy = 0.5 * (pad.size_um.x * sa + pad.size_um.y * ca);
    return {pad.position_um.x - hx, pad.position_um.y - hy,
            pad.position_um.x + hx, pad.position_um.y + hy};
}

bool pad_contacts_filled_polygon(const KiCadPad& pad, const KiCadFilledPolygon& fp) {
    if (fp.pts_um.size() < 3) return false;
    const Box pbb = kicad_pad_bbox_um(pad);
    if (pbb.x1 < fp.bbox_um.x0 - 1.0 || fp.bbox_um.x1 < pbb.x0 - 1.0 ||
        pbb.y1 < fp.bbox_um.y0 - 1.0 || fp.bbox_um.y1 < pbb.y0 - 1.0) {
        return false;
    }
    if (point_in_polygon(pad.position_um, fp.pts_um)) return true;
    const std::array<Vec2, 4> samples = {{
        {0.5 * (pbb.x0 + pad.position_um.x), pad.position_um.y},
        {0.5 * (pbb.x1 + pad.position_um.x), pad.position_um.y},
        {pad.position_um.x, 0.5 * (pbb.y0 + pad.position_um.y)},
        {pad.position_um.x, 0.5 * (pbb.y1 + pad.position_um.y)}
    }};
    for (const Vec2& sp : samples) {
        if (point_in_polygon(sp, fp.pts_um)) return true;
    }
    return dist_point_polyline_closed(pad.position_um, fp.pts_um) <=
           0.5 * std::min(pad.size_um.x, pad.size_um.y) + 1.0;
}

std::string json_esc(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num_str(double v, int prec = 3) {
    if (!std::isfinite(v)) return "null";
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

}  // namespace

const char* power_stage_role_name(PowerStageRole role) {
    switch (role) {
        case PowerStageRole::Custom: return "custom";
        case PowerStageRole::SwitchNode: return "switch_node";
        case PowerStageRole::InputBus: return "input_bus";
        case PowerStageRole::OutputBus: return "output_bus";
        case PowerStageRole::GroundPlane: return "ground_plane";
    }
    return "custom";
}

std::optional<PowerStageRole> parse_power_stage_role(std::string_view name) {
    if (name == "custom") return PowerStageRole::Custom;
    if (name == "switch_node") return PowerStageRole::SwitchNode;
    if (name == "input_bus") return PowerStageRole::InputBus;
    if (name == "output_bus") return PowerStageRole::OutputBus;
    if (name == "ground_plane") return PowerStageRole::GroundPlane;
    return std::nullopt;
}

const char* power_stage_audit_code_name(PowerStageAuditCode code) {
    switch (code) {
        case PowerStageAuditCode::MissingZone: return "power_stage.missing_zone";
        case PowerStageAuditCode::UnfilledZone: return "power_stage.unfilled_zone";
        case PowerStageAuditCode::TerminalUnconnected: return "power_stage.terminal_unconnected";
        case PowerStageAuditCode::TerminalDisconnected: return "power_stage.terminal_disconnected";
        case PowerStageAuditCode::NeckTooNarrow: return "power_stage.neck_too_narrow";
        case PowerStageAuditCode::PriorityOrder: return "power_stage.priority_order";
        case PowerStageAuditCode::LoadViaExceeded: return "power_stage.load_via_exceeded";
        case PowerStageAuditCode::TransferViaShortfall: return "power_stage.transfer_via_shortfall";
    }
    return "power_stage.missing_zone";
}

std::vector<ZoneFamilySpec> infer_power_stage_zone_families(
    const Board& board,
    const RouterOptions& opt) {
    std::vector<ZoneFamilySpec> out;
    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2 || board.nets.empty()) return out;

    int gnd_net = -1;
    int gnd_pads = -1;
    std::string gnd_name;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (classify_power_rail(board, static_cast<int>(ni)) != PowerRailKind::Ground) continue;
        int cnt = 0;
        for (int pi : board.nets[ni].pads) {
            if (board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) ++cnt;
        }
        if (cnt > gnd_pads || (cnt == gnd_pads && board.nets[ni].name < gnd_name)) {
            gnd_net = static_cast<int>(ni);
            gnd_pads = cnt;
            gnd_name = board.nets[ni].name;
        }
    }

    std::map<std::string, std::vector<int>> comp_pads;
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const Pad& pad = board.pads[pi];
        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
        const std::string& ref = pad.ref;
        if (!ref.empty()) comp_pads[ref].push_back(static_cast<int>(pi));
    }

    auto declared_net_current = [&](std::string_view net_name, double& cur_a, double& dt_c) {
        cur_a = 0.0;
        dt_c = opt.temp_rise_c;
        for (const auto& nc : opt.net_currents) {
            if (nc.net == net_name && nc.current_a > cur_a) {
                cur_a = nc.current_a;
                if (nc.temp_rise_c > 0.0) dt_c = nc.temp_rise_c;
            }
        }
    };

    for (std::size_t sw_ni = 0; sw_ni < board.nets.size(); ++sw_ni) {
        const Net& sw_net = board.nets[sw_ni];
        if (!is_switch_node_name(sw_net.name)) continue;

        std::vector<int> sw_power_pads;
        std::vector<std::string> sw_inductors;
        std::vector<std::string> sw_switches;
        int top_cnt = 0;
        int bot_cnt = 0;
        for (int pi : sw_net.pads) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            if (board.pad_place(pad) != PadPlace::OnBoard) continue;
            const std::string& ref = pad.ref;
            const bool is_ind = ref_has_prefix(ref, 'L');
            const bool is_sw_dev = ref_has_prefix(ref, 'Q') || ref_has_prefix(ref, 'D');
            if (is_ind) sw_inductors.push_back(ref);
            if (is_sw_dev) sw_switches.push_back(ref);
            if (is_ind || is_sw_dev) {
                sw_power_pads.push_back(pi);
                if (pad_touches_layer(pad, 0)) ++top_cnt;
                if (pad_touches_layer(pad, nl - 1)) ++bot_cnt;
            }
        }
        if (sw_inductors.empty() || sw_power_pads.size() < 2) continue;

        std::sort(sw_inductors.begin(), sw_inductors.end());
        sw_inductors.erase(std::unique(sw_inductors.begin(), sw_inductors.end()), sw_inductors.end());
        std::sort(sw_switches.begin(), sw_switches.end());
        sw_switches.erase(std::unique(sw_switches.begin(), sw_switches.end()), sw_switches.end());

        const int outer_li = (top_cnt >= bot_cnt) ? 0 : (nl - 1);
        const std::string& outer_layer_name = board.layers[static_cast<std::size_t>(outer_li)].name;

        int vout_net = -1;
        std::string anchor_pad_id;
        for (const std::string& lref : sw_inductors) {
            auto it = comp_pads.find(lref);
            if (it == comp_pads.end()) continue;
            for (int pi : it->second) {
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                if (pad.net < 0 || pad.net == static_cast<int>(sw_ni) || pad.net == gnd_net) continue;
                vout_net = pad.net;
                anchor_pad_id = pad_identifier(pad);
                break;
            }
            if (vout_net >= 0) break;
        }

        int vin_net = -1;
        for (const std::string& qref : sw_switches) {
            auto it = comp_pads.find(qref);
            if (it == comp_pads.end()) continue;
            for (int pi : it->second) {
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                if (pad.net < 0 || pad.net == static_cast<int>(sw_ni) ||
                    pad.net == vout_net || pad.net == gnd_net) {
                    continue;
                }
                const std::string& cand_name = board.nets[static_cast<std::size_t>(pad.net)].name;
                if (is_input_bus_name(cand_name) ||
                    classify_power_rail(board, pad.net) == PowerRailKind::Power) {
                    vin_net = pad.net;
                    break;
                }
            }
            if (vin_net >= 0) break;
        }
        if (vin_net < 0) {
            for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
                if (static_cast<int>(ni) == static_cast<int>(sw_ni) ||
                    static_cast<int>(ni) == vout_net || static_cast<int>(ni) == gnd_net) {
                    continue;
                }
                if (is_input_bus_name(board.nets[ni].name)) {
                    vin_net = static_cast<int>(ni);
                    break;
                }
            }
        }

        auto collect_layer_pads = [&](int ni, bool power_devices_only) {
            std::vector<std::string> ids;
            for (int pi : board.nets[static_cast<std::size_t>(ni)].pads) {
                const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                if (board.pad_place(pad) != PadPlace::OnBoard) continue;
                if (!pad_touches_layer(pad, outer_li)) continue;
                if (power_devices_only) {
                    const std::string& ref = pad.ref;
                    if (!ref_has_prefix(ref, 'L') && !ref_has_prefix(ref, 'Q') && !ref_has_prefix(ref, 'D')) {
                        continue;
                    }
                }
                ids.push_back(pad_identifier(pad));
            }
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            return ids;
        };

        auto base_clr = [&](int ni, double floor_um) {
            double c = board.default_clearance;
            if (ni >= 0 && static_cast<std::size_t>(ni) < board.nets.size() &&
                board.nets[static_cast<std::size_t>(ni)].clearance > 0.0) {
                c = std::max(c, board.nets[static_cast<std::size_t>(ni)].clearance);
            }
            if (opt.min_clearance_um > 0.0) c = std::max(c, opt.min_clearance_um);
            return std::max(c, floor_um);
        };

        ZoneFamilySpec fam;
        fam.id = "power_stage_" + canonical_leaf_upper(sw_net.name);
        fam.emit_multilayer = true;
        fam.default_min_neck_um = 250.0;

        ZoneFamilyMemberSpec sw_mem;
        sw_mem.name = "Compact SW bridge";
        sw_mem.net = sw_net.name;
        sw_mem.role = PowerStageRole::SwitchNode;
        sw_mem.layers = {outer_layer_name};
        sw_mem.required_pads = collect_layer_pads(static_cast<int>(sw_ni), /*power_devices_only=*/true);
        sw_mem.connect_pads_mode = "yes";
        sw_mem.priority = 4;
        sw_mem.clearance_um = base_clr(static_cast<int>(sw_ni), 240.0);
        sw_mem.min_thickness_um = 180.0;
        sw_mem.min_neck_um = 250.0;
        sw_mem.pad_margin_um = 500.0;
        sw_mem.max_load_vias = 0;
        fam.members.push_back(std::move(sw_mem));

        if (vin_net >= 0) {
            auto vin_pads = collect_layer_pads(vin_net, /*power_devices_only=*/false);
            if (vin_pads.size() >= 2) {
                ZoneFamilyMemberSpec vin_mem;
                vin_mem.name = "Input hot-loop feed";
                vin_mem.net = board.nets[static_cast<std::size_t>(vin_net)].name;
                vin_mem.role = PowerStageRole::InputBus;
                vin_mem.layers = {outer_layer_name};
                vin_mem.required_pads = std::move(vin_pads);
                vin_mem.connect_pads_mode = "yes";
                vin_mem.priority = 3;
                vin_mem.clearance_um = base_clr(vin_net, 240.0);
                vin_mem.min_thickness_um = 180.0;
                vin_mem.min_neck_um = 250.0;
                vin_mem.pad_margin_um = 500.0;
                fam.members.push_back(std::move(vin_mem));
            }
        }

        if (vout_net >= 0) {
            auto vout_pads = collect_layer_pads(vout_net, /*power_devices_only=*/false);
            if (vout_pads.size() >= 2) {
                ZoneFamilyMemberSpec vout_mem;
                vout_mem.name = "Output bus";
                vout_mem.net = board.nets[static_cast<std::size_t>(vout_net)].name;
                vout_mem.role = PowerStageRole::OutputBus;
                vout_mem.layers = {outer_layer_name};
                vout_mem.required_pads = std::move(vout_pads);
                vout_mem.connect_pads_mode = "yes";
                vout_mem.priority = 3;
                vout_mem.clearance_um = base_clr(vout_net, 240.0);
                vout_mem.min_thickness_um = 180.0;
                vout_mem.min_neck_um = 250.0;
                vout_mem.pad_margin_um = 500.0;
                if (nl >= 4 && !anchor_pad_id.empty()) {
                    ParallelTransferSpec pt;
                    pt.target_zone_name = "Parallel output bus";
                    if (outer_li == 0) {
                        pt.target_layers = {
                            board.layers[static_cast<std::size_t>(nl - 2)].name,
                            board.layers[static_cast<std::size_t>(nl - 1)].name
                        };
                    } else {
                        pt.target_layers = {board.layers[1].name, board.layers[0].name};
                    }
                    pt.anchor_pad = anchor_pad_id;
                    double cur_a = 0.0;
                    double dt_c = opt.temp_rise_c;
                    declared_net_current(vout_mem.net, cur_a, dt_c);
                    pt.declared_current_a = cur_a;
                    pt.temp_rise_c = dt_c;
                    pt.via_diameter_um = 600.0;
                    pt.via_drill_um = 300.0;
                    pt.via_plating_um = kDefaultViaPlatingUm;
                    pt.via_pitch_um = 900.0;
                    pt.parallel_sharing_factor = 0.85;
                    pt.min_vias = (cur_a > 0.0) ? 0 : 5;
                    vout_mem.parallel_transfer = std::move(pt);
                }
                fam.members.push_back(std::move(vout_mem));
            }
        }

        if (gnd_net >= 0) {
            ZoneFamilyMemberSpec gnd_mem;
            gnd_mem.name = "Ground return and heat spreading";
            gnd_mem.net = gnd_name;
            gnd_mem.role = PowerStageRole::GroundPlane;
            gnd_mem.whole_board = true;
            for (const auto& ly : board.layers) gnd_mem.layers.push_back(ly.name);
            gnd_mem.connect_pads_mode = "yes";
            gnd_mem.priority = 0;
            gnd_mem.clearance_um = base_clr(gnd_net, 240.0);
            gnd_mem.min_thickness_um = 180.0;
            gnd_mem.min_neck_um = 250.0;
            fam.members.push_back(std::move(gnd_mem));
        }

        out.push_back(std::move(fam));
    }
    return out;
}

PowerStageSynthesisReport synthesize_power_stage_pours(
    const Board& board,
    const RouterOptions& opt,
    const std::vector<ZoneFamilySpec>& explicit_families) {
    PowerStageSynthesisReport report;
    std::vector<ZoneFamilySpec> families = explicit_families;

    if (opt.power_stage_pours) {
        std::set<std::string> covered_nets;
        for (const auto& fam : families) {
            for (const auto& mem : fam.members) {
                if (mem.role == PowerStageRole::SwitchNode) covered_nets.insert(mem.net);
            }
        }
        auto inferred = infer_power_stage_zone_families(board, opt);
        for (auto& fam : inferred) {
            bool dup = false;
            for (const auto& mem : fam.members) {
                if (mem.role == PowerStageRole::SwitchNode && covered_nets.count(mem.net)) {
                    dup = true;
                    break;
                }
            }
            if (!dup) families.push_back(std::move(fam));
        }
    }

    if (families.empty()) return report;
    report.enabled = true;
    report.families = families;

    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) {
        report.refusals.push_back("power stage pours require at least 2 copper layers");
        return report;
    }

    const KiCadStackup stackup = build_effective_stackup(board, opt);
    const double edge_inset = std::max(opt.edge_clearance_um, 250.0);
    std::vector<PlacedBridgeShape> placed_bridges;

    auto resolve_thickness = [&](const std::string& layer_name, int layer_idx,
                                 double& out_um, std::string& out_src) {
        const bool is_outer = (layer_idx == 0 || layer_idx == nl - 1);
        const LayerCopperThickness lct = resolve_layer_copper_thickness_um(stackup, layer_name, is_outer);
        out_um = lct.finished_thickness_um > 0.0 ? lct.finished_thickness_um
                                                 : (is_outer ? kDefaultOuterThicknessUm : kDefaultInnerThicknessUm);
        out_src = (lct.source == ThicknessSource::Stackup) ? "stackup" : "default";
    };

    for (const auto& fam : families) {
        std::vector<std::size_t> order(fam.members.size());
        for (std::size_t i = 0; i < fam.members.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            if (fam.members[a].priority != fam.members[b].priority) {
                return fam.members[a].priority > fam.members[b].priority;
            }
            return fam.members[a].name < fam.members[b].name;
        });

        for (std::size_t mi : order) {
            const ZoneFamilyMemberSpec& mem = fam.members[mi];
            const int net_idx = board.net_index(mem.net);
            if (net_idx < 0) {
                report.refusals.push_back("zone family '" + fam.id + "' member '" + mem.name +
                                          "': net '" + mem.net + "' not found on board");
                continue;
            }

            std::vector<int> layer_indices;
            std::vector<std::string> layer_names;
            for (const std::string& lname : mem.layers) {
                const int li = board.layer_index(lname);
                if (li < 0) {
                    report.refusals.push_back("zone family '" + fam.id + "' member '" + mem.name +
                                              "': layer '" + lname + "' not found on board");
                    continue;
                }
                if (std::find(layer_indices.begin(), layer_indices.end(), li) == layer_indices.end()) {
                    layer_indices.push_back(li);
                    layer_names.push_back(board.layers[static_cast<std::size_t>(li)].name);
                }
            }
            if (layer_indices.empty()) continue;

            const double eff_min_neck = mem.min_neck_um > 0.0 ? mem.min_neck_um : fam.default_min_neck_um;
            std::vector<Vec2> outline;

            if (mem.whole_board) {
                outline = inset_board_outline(board, edge_inset);
                if (outline.size() < 3) {
                    report.refusals.push_back("zone family '" + fam.id + "' member '" + mem.name +
                                              "': board outline too small for edge inset");
                    continue;
                }
            } else {
                std::vector<int> pad_indices;
                bool missing_pad = false;
                if (!mem.required_pads.empty()) {
                    for (const std::string& pid : mem.required_pads) {
                        const int pi = match_pad_on_net(board, net_idx, pid);
                        if (pi < 0) {
                            report.refusals.push_back("zone family '" + fam.id + "' member '" + mem.name +
                                                      "': required pad '" + pid + "' not found on net '" + mem.net + "'");
                            missing_pad = true;
                            continue;
                        }
                        if (std::find(pad_indices.begin(), pad_indices.end(), pi) == pad_indices.end()) {
                            pad_indices.push_back(pi);
                        }
                    }
                } else {
                    for (int pi : board.nets[static_cast<std::size_t>(net_idx)].pads) {
                        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
                        for (int li : layer_indices) {
                            if (pad_touches_layer(pad, li)) {
                                pad_indices.push_back(pi);
                                break;
                            }
                        }
                    }
                }
                if (missing_pad || pad_indices.empty()) continue;

                outline = build_terminal_bridge_outline(
                    board, net_idx, layer_indices, pad_indices,
                    mem.clearance_um, mem.pad_margin_um, eff_min_neck,
                    edge_inset, opt.clearance_margin_um, placed_bridges, mem.priority);
                if (outline.size() < 3 || std::abs(poly_signed_area_um2(outline)) < 1.0e5) {
                    report.refusals.push_back("zone family '" + fam.id + "' member '" + mem.name +
                                              "': could not synthesize clearance-safe bridge outline");
                    continue;
                }
                placed_bridges.push_back({net_idx, mem.priority, layer_indices, Shape::polygon(outline)});
            }

            auto emit_planned_zone = [&](const std::string& zname,
                                         const std::vector<int>& z_layers,
                                         const std::vector<std::string>& z_layer_names,
                                         PlaneTopology topo,
                                         int prio,
                                         double clr_um,
                                         double min_thick_um,
                                         const std::vector<Vec2>& z_outline,
                                         const std::vector<std::string>& req_pads,
                                         std::optional<int> max_vias) {
                auto make_one = [&](const std::vector<int>& ls, const std::vector<std::string>& lns) {
                    PlannedPlaneZone pz;
                    pz.net = net_idx;
                    pz.net_name = mem.net;
                    pz.layer = ls.front();
                    pz.layer_name = lns.front();
                    pz.layers = ls;
                    pz.layer_names = lns;
                    pz.zone_name = zname;
                    pz.family_id = fam.id;
                    pz.topology = topo;
                    pz.priority = prio;
                    pz.clearance_um = clr_um;
                    pz.min_thickness_um = min_thick_um;
                    pz.thermal_gap_um = std::max(clr_um, 250.0);
                    pz.thermal_bridge_width_um = std::max(min_thick_um, 250.0);
                    pz.connect_pads_mode = mem.connect_pads_mode;
                    pz.outline_dsn = z_outline;
                    pz.area_mm2 = std::abs(poly_signed_area_um2(z_outline)) * 1e-6;
                    pz.required_pads = req_pads;
                    pz.max_load_vias = max_vias;
                    pz.min_neck_um = eff_min_neck;
                    resolve_thickness(pz.layer_name, pz.layer, pz.copper_thickness_um, pz.copper_thickness_source);
                    for (int pi : board.nets[static_cast<std::size_t>(net_idx)].pads) {
                        const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
                        if (board.pad_place(pad) != PadPlace::OnBoard) continue;
                        ++pz.total_pads;
                        if (point_in_polygon(pad.pos, pz.outline_dsn)) {
                            bool on_any = false;
                            for (int li : ls) {
                                if (pad_touches_layer(pad, li)) {
                                    on_any = true;
                                    break;
                                }
                            }
                            if (on_any) ++pz.direct_pads;
                        } else {
                            ++pz.outside_pads;
                        }
                    }
                    pz.served_pads = pz.direct_pads;
                    report.zones.push_back(std::move(pz));
                };

                if (fam.emit_multilayer || z_layers.size() == 1) {
                    make_one(z_layers, z_layer_names);
                } else {
                    for (std::size_t li = 0; li < z_layers.size(); ++li) {
                        make_one({z_layers[li]}, {z_layer_names[li]});
                    }
                }
            };

            emit_planned_zone(
                mem.name, layer_indices, layer_names,
                mem.whole_board ? PlaneTopology::Whole : PlaneTopology::Local,
                mem.priority, mem.clearance_um, mem.min_thickness_um,
                outline, mem.required_pads, mem.max_load_vias);

            if (mem.role == PowerStageRole::GroundPlane && layer_indices.size() >= 2 && !mem.max_load_vias) {
                // Stitch multilayer ground planes together near on-board GND pads (outside higher-priority zones)
                // so inner/opposite-side ground planes never remain isolated copper.
                PowerStageTransferCluster gcl;
                gcl.family_id = fam.id;
                gcl.net = net_idx;
                gcl.net_name = mem.net;
                gcl.source_zone_name = mem.name;
                gcl.target_zone_name = mem.name;
                gcl.anchor_pad = "GND";
                gcl.target_layers = layer_names;
                gcl.via_diameter_um = 600.0;
                gcl.via_drill_um = 300.0;
                const double vr = 0.5 * gcl.via_diameter_um;
                const double clr_guard = mem.clearance_um + opt.clearance_margin_um + vr;
                const double e_guard = edge_inset + vr + opt.clearance_margin_um;
                const double min_sp = std::max(900.0, gcl.via_diameter_um + mem.clearance_um + opt.clearance_margin_um);

                auto gnd_via_clear = [&](Vec2 cand) -> bool {
                    if (!board.inside_outline(cand) || board.dist_to_outline(cand) < e_guard) return false;
                    if (!point_in_polygon(cand, outline) || dist_point_polyline_closed(cand, outline) < vr + 60.0) return false;
                    // Stay strictly outside all higher-priority power-stage zones on any layer so GND vias
                    // tie directly into F.Cu + inner + B.Cu ground without punching through SW/VIN/VOUT.
                    for (const auto& pb : placed_bridges) {
                        if (pb.net == net_idx) continue;
                        if (dist_point_shape(cand, pb.shape) < clr_guard) return false;
                    }
                    for (const Pad& op : board.pads) {
                        if (board.pad_place(op) != PadPlace::OnBoard) continue;
                        if (op.net != net_idx) {
                            for (const auto& cs : op.copper) {
                                if (dist_point_shape(cand, cs.shape) < clr_guard) return false;
                            }
                        } else {
                            // Avoid overlapping SMD pad mask opening directly.
                            for (const auto& cs : op.copper) {
                                if (dist_point_shape(cand, cs.shape) < vr + 150.0) return false;
                            }
                        }
                    }
                    for (const Vec2& prev : gcl.via_positions_dsn) {
                        if (norm(cand - prev) < min_sp - 1e-3) return false;
                    }
                    return true;
                };

                static constexpr std::array<Vec2, 8> kTieDirs = {{
                    {0.0, 1.0}, {0.0, -1.0}, {1.0, 0.0}, {-1.0, 0.0},
                    {0.70710678, 0.70710678}, {-0.70710678, 0.70710678},
                    {0.70710678, -0.70710678}, {-0.70710678, -0.70710678}
                }};
                for (int pi : board.nets[static_cast<std::size_t>(net_idx)].pads) {
                    const Pad& gpad = board.pads[static_cast<std::size_t>(pi)];
                    if (board.pad_place(gpad) != PadPlace::OnBoard) continue;
                    const Box gbb = pad_copper_bbox_on_layers(gpad, layer_indices);
                    const double rad_base = 0.5 * std::max(gbb.x1 - gbb.x0, gbb.y1 - gbb.y0) + vr + 450.0;
                    bool placed_for_pad = false;
                    for (double mult : {1.0, 1.4, 1.8}) {
                        for (const Vec2& dir : kTieDirs) {
                            const Vec2 cand{gpad.pos.x + dir.x * rad_base * mult,
                                            gpad.pos.y + dir.y * rad_base * mult};
                            if (gnd_via_clear(cand)) {
                                gcl.via_positions_dsn.push_back(cand);
                                placed_for_pad = true;
                                break;
                            }
                        }
                        if (placed_for_pad) break;
                    }
                }
                gcl.required_vias = static_cast<int>(gcl.via_positions_dsn.size());
                gcl.placed_vias = static_cast<int>(gcl.via_positions_dsn.size());
                if (!gcl.via_positions_dsn.empty()) {
                    report.transfer_clusters.push_back(std::move(gcl));
                }
            }

            if (mem.parallel_transfer.has_value()) {
                const ParallelTransferSpec& pt = *mem.parallel_transfer;
                std::vector<int> t_layers;
                std::vector<std::string> t_layer_names;
                for (const std::string& tl : pt.target_layers) {
                    const int tli = board.layer_index(tl);
                    if (tli < 0) continue;
                    if (std::find(t_layers.begin(), t_layers.end(), tli) == t_layers.end()) {
                        t_layers.push_back(tli);
                        t_layer_names.push_back(board.layers[static_cast<std::size_t>(tli)].name);
                    }
                }
                const int anchor_pi = match_pad_on_net(board, net_idx, pt.anchor_pad);
                if (!t_layers.empty() && anchor_pi >= 0) {
                    std::vector<int> parallel_pads;
                    parallel_pads.push_back(anchor_pi);
                    for (const std::string& pid : mem.required_pads) {
                        const int pi = match_pad_on_net(board, net_idx, pid);
                        if (pi >= 0 && std::find(parallel_pads.begin(), parallel_pads.end(), pi) == parallel_pads.end()) {
                            parallel_pads.push_back(pi);
                        }
                    }
                    const double p_clr = std::max(mem.clearance_um, 260.0);
                    const double p_min_thick = std::max(mem.min_thickness_um, 200.0);
                    std::vector<Vec2> parallel_outline = build_terminal_bridge_outline(
                        board, net_idx, t_layers, parallel_pads,
                        p_clr, std::max(mem.pad_margin_um, 700.0), eff_min_neck,
                        edge_inset, opt.clearance_margin_um, placed_bridges, mem.priority);
                    if (parallel_outline.size() >= 3 && std::abs(poly_signed_area_um2(parallel_outline)) >= 1.0e5) {
                        placed_bridges.push_back({net_idx, mem.priority, t_layers, Shape::polygon(parallel_outline)});
                        const std::string pz_name =
                            pt.target_zone_name.empty() ? (mem.name + " parallel") : pt.target_zone_name;
                        emit_planned_zone(
                            pz_name, t_layers, t_layer_names,
                            PlaneTopology::Local, mem.priority, p_clr, p_min_thick,
                            parallel_outline, {}, std::nullopt);

                        PowerStageTransferCluster cl = build_transfer_cluster(
                            board, opt, stackup, fam.id, net_idx, mem.name, layer_names.front(),
                            outline, parallel_outline, pt, anchor_pi, p_clr);
                        if (!report.zones.empty()) {
                            report.zones.back().declared_current_a = pt.declared_current_a;
                            report.zones.back().required_vias = cl.required_vias;
                            report.zones.back().parallel_vias_added = cl.placed_vias;
                        }
                        report.transfer_clusters.push_back(std::move(cl));
                    } else {
                        report.refusals.push_back("zone family '" + fam.id + "' parallel transfer '" +
                                                  pt.target_zone_name + "': no clearance-safe parallel outline");
                    }
                } else {
                    report.refusals.push_back("zone family '" + fam.id + "' parallel transfer '" +
                                              pt.target_zone_name + "': invalid target layers or anchor pad '" +
                                              pt.anchor_pad + "'");
                }
            }
        }
    }

    report.notes.push_back(
        "power stage pours: synthesized " + std::to_string(report.zones.size()) +
        " zones and " + std::to_string(report.transfer_clusters.size()) +
        " parallel transfer clusters across " + std::to_string(families.size()) + " family/families");
    return report;
}

NeckMeasurement measure_polygon_terminal_neck_um(
    const KiCadFilledPolygon& filled_poly,
    const Box& pad_a_um,
    const Box& pad_b_um) {
    NeckMeasurement res;
    if (filled_poly.pts_um.size() < 3) return res;

    Box bb = filled_poly.bbox_um;
    if (bb.empty()) {
        for (const Vec2& p : filled_poly.pts_um) bb.add(p);
    }
    const double span_x = bb.x1 - bb.x0;
    const double span_y = bb.y1 - bb.y0;
    if (!(span_x > 1.0) || !(span_y > 1.0)) return res;

    double cell_um = 20.0;
    if ((span_x / cell_um) * (span_y / cell_um) > 160000.0) {
        cell_um = std::ceil(std::sqrt((span_x * span_y) / 160000.0) / 5.0) * 5.0;
    }
    const int nx = std::max(3, static_cast<int>(std::ceil(span_x / cell_um)) + 2);
    const int ny = std::max(3, static_cast<int>(std::ceil(span_y / cell_um)) + 2);
    const double origin_x = bb.x0 - cell_um;
    const double origin_y = bb.y0 - cell_um;
    const std::size_t ncells = static_cast<std::size_t>(nx * ny);

    std::vector<std::uint8_t> inside(ncells, 0);
    const std::size_t nv = filled_poly.pts_um.size();
    std::vector<double> xs;
    xs.reserve(32);
    for (int gy = 0; gy < ny; ++gy) {
        const double cy = origin_y + (gy + 0.5) * cell_um;
        xs.clear();
        for (std::size_t i = 0; i < nv; ++i) {
            const Vec2& a = filled_poly.pts_um[i];
            const Vec2& b = filled_poly.pts_um[(i + 1) % nv];
            if ((a.y > cy) != (b.y > cy)) {
                xs.push_back(a.x + (cy - a.y) * (b.x - a.x) / (b.y - a.y));
            }
        }
        if (xs.size() < 2) continue;
        std::sort(xs.begin(), xs.end());
        for (std::size_t k = 0; k + 1 < xs.size(); k += 2) {
            const int gx0 = std::max(0, static_cast<int>(std::ceil((xs[k] - origin_x) / cell_um - 0.5)));
            const int gx1 = std::min(nx - 1, static_cast<int>(std::floor((xs[k + 1] - origin_x) / cell_um - 0.5)));
            for (int gx = gx0; gx <= gx1; ++gx) {
                inside[static_cast<std::size_t>(gy * nx + gx)] = 1;
            }
        }
    }

    constexpr double kInf = 1e18;
    std::vector<double> dt(ncells, kInf);
    std::vector<double> col_in(static_cast<std::size_t>(ny), 0.0);
    std::vector<double> col_out(static_cast<std::size_t>(ny), 0.0);
    for (int gx = 0; gx < nx; ++gx) {
        for (int gy = 0; gy < ny; ++gy) {
            col_in[static_cast<std::size_t>(gy)] =
                inside[static_cast<std::size_t>(gy * nx + gx)] ? kInf : 0.0;
        }
        edt_1d(col_in, ny, col_out);
        for (int gy = 0; gy < ny; ++gy) {
            dt[static_cast<std::size_t>(gy * nx + gx)] = col_out[static_cast<std::size_t>(gy)];
        }
    }
    std::vector<double> row_in(static_cast<std::size_t>(nx), 0.0);
    std::vector<double> row_out(static_cast<std::size_t>(nx), 0.0);
    for (int gy = 0; gy < ny; ++gy) {
        for (int gx = 0; gx < nx; ++gx) {
            row_in[static_cast<std::size_t>(gx)] = dt[static_cast<std::size_t>(gy * nx + gx)];
        }
        edt_1d(row_in, nx, row_out);
        for (int gx = 0; gx < nx; ++gx) {
            dt[static_cast<std::size_t>(gy * nx + gx)] = row_out[static_cast<std::size_t>(gx)];
        }
    }

    std::vector<double> local_w(ncells, 0.0);
    for (std::size_t idx = 0; idx < ncells; ++idx) {
        if (!inside[idx]) continue;
        const double d_cells = std::sqrt(std::max(0.0, dt[idx]));
        local_w[idx] = std::max(0.0, 2.0 * (d_cells - 0.5) * cell_um);
    }

    auto collect_pad_cells = [&](const Box& pbb) {
        std::vector<int> cells;
        const Box qbb = pbb.inflated(cell_um);
        const int gx0 = std::max(0, static_cast<int>(std::floor((qbb.x0 - origin_x) / cell_um)));
        const int gx1 = std::min(nx - 1, static_cast<int>(std::ceil((qbb.x1 - origin_x) / cell_um)));
        const int gy0 = std::max(0, static_cast<int>(std::floor((qbb.y0 - origin_y) / cell_um)));
        const int gy1 = std::min(ny - 1, static_cast<int>(std::ceil((qbb.y1 - origin_y) / cell_um)));
        for (int gy = gy0; gy <= gy1; ++gy) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                const int idx = gy * nx + gx;
                if (inside[static_cast<std::size_t>(idx)]) cells.push_back(idx);
            }
        }
        return cells;
    };

    const std::vector<int> src_cells = collect_pad_cells(pad_a_um);
    const std::vector<int> dst_cells = collect_pad_cells(pad_b_um);
    if (src_cells.empty() || dst_cells.empty()) return res;

    std::vector<std::uint8_t> is_dst(ncells, 0);
    for (int idx : dst_cells) is_dst[static_cast<std::size_t>(idx)] = 1;

    std::vector<double> best(ncells, -1.0);
    std::vector<int> parent(ncells, -1);
    struct HeapItem {
        long long q_width = 0;
        int cell = 0;
        bool operator<(const HeapItem& o) const {
            if (q_width != o.q_width) return q_width < o.q_width;
            return cell > o.cell;
        }
    };
    std::priority_queue<HeapItem> pq;
    for (int s : src_cells) {
        const std::size_t su = static_cast<std::size_t>(s);
        const double w0 = std::max(local_w[su], 1.0);
        if (w0 > best[su]) {
            best[su] = w0;
            pq.push({static_cast<long long>(std::llround(w0 * 100.0)), s});
        }
    }

    static constexpr std::array<std::pair<int, int>, 8> kDirs8 = {{
        {1, 0}, {-1, 0}, {0, 1}, {0, -1},
        {1, 1}, {-1, 1}, {1, -1}, {-1, -1}
    }};

    int hit_dst = -1;
    while (!pq.empty()) {
        const HeapItem top = pq.top();
        pq.pop();
        const std::size_t cu = static_cast<std::size_t>(top.cell);
        if (top.q_width < static_cast<long long>(std::llround(best[cu] * 100.0))) continue;
        if (is_dst[cu]) {
            hit_dst = top.cell;
            break;
        }
        const int gx = top.cell % nx;
        const int gy = top.cell / nx;
        for (const auto& [ddx, ddy] : kDirs8) {
            const int ngx = gx + ddx;
            const int ngy = gy + ddy;
            if (ngx < 0 || ngy < 0 || ngx >= nx || ngy >= ny) continue;
            const int nxt = ngy * nx + ngx;
            const std::size_t nu = static_cast<std::size_t>(nxt);
            if (!inside[nu]) continue;
            if (ddx != 0 && ddy != 0) {
                if (!inside[static_cast<std::size_t>(gy * nx + ngx)] ||
                    !inside[static_cast<std::size_t>(ngy * nx + gx)]) {
                    continue;
                }
            }
            const double cand_w = std::min(best[cu], local_w[nu]);
            if (cand_w > best[nu] + 1e-6) {
                best[nu] = cand_w;
                parent[nu] = top.cell;
                pq.push({static_cast<long long>(std::llround(cand_w * 100.0)), nxt});
            }
        }
    }

    if (hit_dst < 0) return res;

    res.connected = true;
    res.min_neck_um = best[static_cast<std::size_t>(hit_dst)];
    int min_cell = hit_dst;
    double min_cell_w = local_w[static_cast<std::size_t>(hit_dst)];
    for (int cur = hit_dst; cur >= 0; cur = parent[static_cast<std::size_t>(cur)]) {
        const double cw = local_w[static_cast<std::size_t>(cur)];
        if (cw < min_cell_w) {
            min_cell_w = cw;
            min_cell = cur;
        }
    }
    const int bgx = min_cell % nx;
    const int bgy = min_cell / nx;
    res.bottleneck_um = {origin_x + (bgx + 0.5) * cell_um, origin_y + (bgy + 0.5) * cell_um};
    return res;
}

PowerStageAuditReport audit_power_stage_pours(
    const KiCadPcb& pcb,
    const std::vector<ZoneFamilySpec>& families,
    const KiCadDesignRules* rules) {
    (void)rules;
    PowerStageAuditReport report;
    if (families.empty()) return report;
    report.enabled = true;
    report.families_audited = static_cast<int>(families.size());

    auto match_zone = [&](const std::string& name, const std::string& net,
                          const std::vector<std::string>& layers) -> const KiCadZone* {
        for (const auto& z : pcb.zones) {
            if (z.is_keepout) continue;
            if (!name.empty() && z.name == name && z.net_name == net) return &z;
        }
        for (const auto& z : pcb.zones) {
            if (z.is_keepout || z.net_name != net) continue;
            for (const auto& req_l : layers) {
                if (std::find(z.layers.begin(), z.layers.end(), req_l) != z.layers.end()) return &z;
            }
        }
        return nullptr;
    };

    for (const auto& fam : families) {
        std::vector<std::pair<const ZoneFamilyMemberSpec*, const KiCadZone*>> resolved;
        resolved.reserve(fam.members.size());

        for (const auto& mem : fam.members) {
            ++report.members_audited;
            PowerStageMemberAudit ma;
            ma.family_id = fam.id;
            ma.zone_name = mem.name;
            ma.net_name = mem.net;
            ma.layers = mem.layers;
            ma.declared_priority = mem.priority;
            ma.connect_pads_mode = mem.connect_pads_mode;
            ma.min_neck_um = mem.min_neck_um > 0.0 ? mem.min_neck_um : fam.default_min_neck_um;
            ma.required_terminals = static_cast<int>(mem.required_pads.size());
            ma.max_load_vias = mem.max_load_vias;

            bool member_ok = true;
            const KiCadZone* kz = match_zone(mem.name, mem.net, mem.layers);
            resolved.push_back({&mem, kz});

            if (!kz) {
                member_ok = false;
                report.findings.push_back({
                    PowerStageAuditCode::MissingZone, fam.id, mem.name, mem.net,
                    mem.layers.empty() ? "" : mem.layers.front(), "", 0.0, 1.0, {},
                    "required power-stage zone is absent from PCB"
                });
                ma.passed = false;
                report.members.push_back(std::move(ma));
                continue;
            }

            ma.actual_priority = kz->priority;
            if (kz->priority != mem.priority) {
                member_ok = false;
                report.findings.push_back({
                    PowerStageAuditCode::PriorityOrder, fam.id, mem.name, mem.net,
                    mem.layers.empty() ? "" : mem.layers.front(), "",
                    static_cast<double>(kz->priority), static_cast<double>(mem.priority), {},
                    "zone priority does not match declared family priority"
                });
            }

            for (const std::string& req_layer : mem.layers) {
                bool has_fill = false;
                for (const auto& fp : kz->filled_polygons) {
                    if (fp.layer == req_layer && !fp.is_island && fp.pts_um.size() >= 3) {
                        has_fill = true;
                        break;
                    }
                }
                if (!has_fill) {
                    member_ok = false;
                    report.findings.push_back({
                        PowerStageAuditCode::UnfilledZone, fam.id, mem.name, mem.net,
                        req_layer, "", 0.0, 1.0, {},
                        "zone has no refilled copper polygon on required layer"
                    });
                }
            }

            int net_vias = 0;
            for (const auto& v : pcb.vias) {
                if (v.net_name == mem.net) ++net_vias;
            }
            ma.load_vias_found = net_vias;
            if (mem.max_load_vias && net_vias > *mem.max_load_vias) {
                member_ok = false;
                report.findings.push_back({
                    PowerStageAuditCode::LoadViaExceeded, fam.id, mem.name, mem.net,
                    mem.layers.empty() ? "" : mem.layers.front(), "",
                    static_cast<double>(net_vias), static_cast<double>(*mem.max_load_vias), {},
                    "net exceeds forbidden load-current via limit"
                });
            }

            if (!mem.required_pads.empty()) {
                struct TermHit {
                    std::string id;
                    const KiCadPad* pad = nullptr;
                    const KiCadFilledPolygon* fp = nullptr;
                };
                std::vector<TermHit> hits;
                for (const std::string& pid : mem.required_pads) {
                    const KiCadPad* pad = find_kicad_pad(pcb, pid, mem.net);
                    if (!pad) {
                        member_ok = false;
                        report.findings.push_back({
                            PowerStageAuditCode::TerminalUnconnected, fam.id, mem.name, mem.net,
                            mem.layers.empty() ? "" : mem.layers.front(), pid, 0.0, 1.0, {},
                            "required terminal pad not found on board"
                        });
                        continue;
                    }
                    const KiCadFilledPolygon* hit_fp = nullptr;
                    for (const auto& fp : kz->filled_polygons) {
                        if (fp.is_island) continue;
                        if (std::find(mem.layers.begin(), mem.layers.end(), fp.layer) == mem.layers.end()) continue;
                        if (pad_contacts_filled_polygon(*pad, fp)) {
                            hit_fp = &fp;
                            break;
                        }
                    }
                    if (!hit_fp) {
                        member_ok = false;
                        report.findings.push_back({
                            PowerStageAuditCode::TerminalUnconnected, fam.id, mem.name, mem.net,
                            mem.layers.empty() ? "" : mem.layers.front(), pid, 0.0, 1.0, pad->position_um,
                            "required terminal pad does not contact refilled zone polygon"
                        });
                    } else {
                        ++ma.contacted_terminals;
                        hits.push_back({pid, pad, hit_fp});
                    }
                }

                if (hits.size() >= 2) {
                    bool all_conn = (static_cast<int>(hits.size()) == ma.required_terminals);
                    double worst_neck = std::numeric_limits<double>::infinity();
                    for (std::size_t a = 0; a < hits.size(); ++a) {
                        for (std::size_t b = a + 1; b < hits.size(); ++b) {
                            if (hits[a].fp != hits[b].fp) {
                                all_conn = false;
                                member_ok = false;
                                report.findings.push_back({
                                    PowerStageAuditCode::TerminalDisconnected, fam.id, mem.name, mem.net,
                                    hits[a].fp->layer, hits[a].id + "<->" + hits[b].id,
                                    0.0, ma.min_neck_um, hits[a].pad->position_um,
                                    "required terminals lie in disconnected filled polygons"
                                });
                                continue;
                            }
                            const NeckMeasurement nm = measure_polygon_terminal_neck_um(
                                *hits[a].fp, kicad_pad_bbox_um(*hits[a].pad), kicad_pad_bbox_um(*hits[b].pad));
                            if (!nm.connected) {
                                all_conn = false;
                                member_ok = false;
                                report.findings.push_back({
                                    PowerStageAuditCode::TerminalDisconnected, fam.id, mem.name, mem.net,
                                    hits[a].fp->layer, hits[a].id + "<->" + hits[b].id,
                                    0.0, ma.min_neck_um, hits[a].pad->position_um,
                                    "no continuous refilled copper path connects required terminals"
                                });
                            } else {
                                worst_neck = std::min(worst_neck, nm.min_neck_um);
                                if (nm.min_neck_um + 1e-6 < ma.min_neck_um) {
                                    member_ok = false;
                                    report.findings.push_back({
                                        PowerStageAuditCode::NeckTooNarrow, fam.id, mem.name, mem.net,
                                        hits[a].fp->layer, hits[a].id + "<->" + hits[b].id,
                                        nm.min_neck_um, ma.min_neck_um, nm.bottleneck_um,
                                        "surviving copper neck width is below min_neck_um"
                                    });
                                }
                            }
                        }
                    }
                    ma.all_terminals_connected = all_conn;
                    if (std::isfinite(worst_neck)) ma.measured_neck_um = worst_neck;
                } else if (ma.required_terminals == 1 && ma.contacted_terminals == 1) {
                    ma.all_terminals_connected = true;
                    ma.measured_neck_um = ma.min_neck_um;
                }
            } else {
                ma.all_terminals_connected = true;
            }

            if (mem.parallel_transfer.has_value()) {
                const ParallelTransferSpec& pt = *mem.parallel_transfer;
                const KiCadZone* pzone = match_zone(pt.target_zone_name, mem.net, pt.target_layers);
                if (!pzone) {
                    member_ok = false;
                    report.findings.push_back({
                        PowerStageAuditCode::MissingZone, fam.id, pt.target_zone_name, mem.net,
                        pt.target_layers.empty() ? "" : pt.target_layers.front(), pt.anchor_pad,
                        0.0, 1.0, {},
                        "linked parallel load-sharing zone is absent from PCB"
                    });
                } else {
                    for (const std::string& tl : pt.target_layers) {
                        bool has_fill = false;
                        for (const auto& fp : pzone->filled_polygons) {
                            if (fp.layer == tl && !fp.is_island && fp.pts_um.size() >= 3) {
                                has_fill = true;
                                break;
                            }
                        }
                        if (!has_fill) {
                            member_ok = false;
                            report.findings.push_back({
                                PowerStageAuditCode::UnfilledZone, fam.id, pt.target_zone_name, mem.net,
                                tl, pt.anchor_pad, 0.0, 1.0, {},
                                "linked parallel zone has no refilled copper polygon on target layer"
                            });
                        }
                    }
                }

                int req_vias = pt.min_vias;
                if (pt.declared_current_a > 0.0 && !mem.layers.empty() && !pt.target_layers.empty()) {
                    const ViaBarrelSpec barrel = make_via_barrel_spec(
                        pcb.stackup, mem.layers.front(), pt.target_layers.back(),
                        pt.via_drill_um, pt.via_plating_um);
                    CurrentSizingConfig cfg;
                    cfg.delta_t_c = pt.temp_rise_c > 0.0 ? pt.temp_rise_c : kDefaultDeltaTC;
                    const ViaCountResult vc =
                        required_via_count(pt.declared_current_a, barrel, cfg, pt.parallel_sharing_factor);
                    if (vc.resolved) req_vias = std::max(req_vias, vc.required_vias);
                }
                if (req_vias <= 0) req_vias = 1;
                ma.transfer_vias_required = req_vias;

                const KiCadPad* apad = find_kicad_pad(pcb, pt.anchor_pad, mem.net);
                const double cluster_r = std::max(6000.0, static_cast<double>(req_vias) * pt.via_pitch_um * 1.5);
                int found_vias = 0;
                for (const auto& v : pcb.vias) {
                    if (v.net_name != mem.net) continue;
                    bool spans_src = mem.layers.empty() || v.spans_layer(mem.layers.front());
                    bool spans_dst = false;
                    for (const std::string& tl : pt.target_layers) {
                        if (v.spans_layer(tl)) {
                            spans_dst = true;
                            break;
                        }
                    }
                    if (!spans_src || !spans_dst) continue;
                    if (apad && norm(v.position_um - apad->position_um) > cluster_r) continue;
                    ++found_vias;
                }
                ma.transfer_vias_found = found_vias;
                if (found_vias < req_vias) {
                    member_ok = false;
                    report.findings.push_back({
                        PowerStageAuditCode::TransferViaShortfall, fam.id, pt.target_zone_name, mem.net,
                        pt.target_layers.empty() ? "" : pt.target_layers.front(), pt.anchor_pad,
                        static_cast<double>(found_vias), static_cast<double>(req_vias),
                        apad ? apad->position_um : Vec2{},
                        "parallel output transfer cluster has fewer vias than required at anchor pad"
                    });
                }
            }

            ma.passed = member_ok;
            report.members.push_back(std::move(ma));
        }

        auto role_rank = [](PowerStageRole r) -> int {
            switch (r) {
                case PowerStageRole::SwitchNode: return 3;
                case PowerStageRole::InputBus:
                case PowerStageRole::OutputBus: return 2;
                case PowerStageRole::GroundPlane: return 1;
                case PowerStageRole::Custom: return 0;
            }
            return 0;
        };
        for (std::size_t a = 0; a < resolved.size(); ++a) {
            for (std::size_t b = a + 1; b < resolved.size(); ++b) {
                const auto* ma_spec = resolved[a].first;
                const auto* za = resolved[a].second;
                const auto* mb_spec = resolved[b].first;
                const auto* zb = resolved[b].second;
                if (!za || !zb) continue;
                const int ra = role_rank(ma_spec->role);
                const int rb = role_rank(mb_spec->role);
                if (ra == 0 || rb == 0 || ra == rb) continue;
                bool share_layer = false;
                std::string shared_layer;
                for (const auto& la : za->layers) {
                    if (std::find(zb->layers.begin(), zb->layers.end(), la) != zb->layers.end()) {
                        share_layer = true;
                        shared_layer = la;
                        break;
                    }
                }
                if (!share_layer) continue;
                const bool bad_order = (ra > rb) ? (za->priority <= zb->priority)
                                                 : (zb->priority <= za->priority);
                if (bad_order) {
                    report.findings.push_back({
                        PowerStageAuditCode::PriorityOrder, fam.id,
                        ra > rb ? ma_spec->name : mb_spec->name,
                        ra > rb ? ma_spec->net : mb_spec->net,
                        shared_layer, "",
                        static_cast<double>(ra > rb ? za->priority : zb->priority),
                        static_cast<double>((ra > rb ? zb->priority : za->priority) + 1),
                        {},
                        "priority nesting violates SW > VIN/VOUT > GND on shared layer"
                    });
                }
            }
        }
    }

    report.passed = report.findings.empty();
    return report;
}

std::string format_power_stage_audit_json(const PowerStageAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "    \"enabled\": " << (report.enabled ? "true" : "false") << ",\n";
    o << "    \"passed\": " << (report.passed ? "true" : "false") << ",\n";
    o << "    \"families_audited\": " << report.families_audited << ",\n";
    o << "    \"members_audited\": " << report.members_audited << ",\n";
    o << "    \"members\": [\n";
    for (std::size_t i = 0; i < report.members.size(); ++i) {
        const auto& m = report.members[i];
        o << "      {"
          << "\"family_id\":" << json_esc(m.family_id) << ","
          << "\"zone_name\":" << json_esc(m.zone_name) << ","
          << "\"net\":" << json_esc(m.net_name) << ","
          << "\"layers\":[";
        for (std::size_t j = 0; j < m.layers.size(); ++j) {
            if (j) o << ",";
            o << json_esc(m.layers[j]);
        }
        o << "],\"declared_priority\":" << m.declared_priority
          << ",\"actual_priority\":" << m.actual_priority
          << ",\"connect_pads_mode\":" << json_esc(m.connect_pads_mode)
          << ",\"required_terminals\":" << m.required_terminals
          << ",\"contacted_terminals\":" << m.contacted_terminals
          << ",\"all_terminals_connected\":" << (m.all_terminals_connected ? "true" : "false")
          << ",\"min_neck_um\":" << json_num_str(m.min_neck_um, 2)
          << ",\"measured_neck_um\":" << json_num_str(m.measured_neck_um, 2)
          << ",\"load_vias_found\":" << m.load_vias_found
          << ",\"max_load_vias\":" << (m.max_load_vias ? std::to_string(*m.max_load_vias) : "null")
          << ",\"transfer_vias_required\":" << m.transfer_vias_required
          << ",\"transfer_vias_found\":" << m.transfer_vias_found
          << ",\"passed\":" << (m.passed ? "true" : "false")
          << "}" << (i + 1 < report.members.size() ? "," : "") << "\n";
    }
    o << "    ],\n";
    o << "    \"findings\": [\n";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        o << "      {"
          << "\"code\":" << json_esc(power_stage_audit_code_name(f.code)) << ","
          << "\"family_id\":" << json_esc(f.family_id) << ","
          << "\"zone_name\":" << json_esc(f.zone_name) << ","
          << "\"net\":" << json_esc(f.net_name) << ","
          << "\"layer\":" << json_esc(f.layer) << ","
          << "\"terminal\":" << json_esc(f.terminal) << ","
          << "\"measured_value\":" << json_num_str(f.measured_value, 3) << ","
          << "\"required_value\":" << json_num_str(f.required_value, 3) << ","
          << "\"pos_mm\":[" << json_num_str(f.position_um.x / 1000.0, 4) << ","
          << json_num_str(f.position_um.y / 1000.0, 4) << "],"
          << "\"detail\":" << json_esc(f.detail)
          << "}" << (i + 1 < report.findings.size() ? "," : "") << "\n";
    }
    o << "    ]\n";
    o << "  }";
    return o.str();
}

PowerStageApplyResult apply_power_stage_pours_with_rollback(
    const KiCadPcb& base_pcb,
    const Board& board,
    const RouterOptions& opt,
    const std::vector<ZoneFamilySpec>& explicit_families,
    const std::function<bool(const KiCadPcb&, KiCadPcb&, std::string&)>& refill_fn,
    const KiCadDesignRules* rules) {
    PowerStageApplyResult out;
    out.resulting_pcb = base_pcb;
    out.synthesis = synthesize_power_stage_pours(board, opt, explicit_families);
    if (!out.synthesis.enabled) return out;
    if (!out.synthesis.refusals.empty() || out.synthesis.zones.empty()) {
        out.rolled_back = true;
        out.rollback_reason = out.synthesis.refusals.empty()
                                  ? "synthesis produced zero power-stage zones"
                                  : out.synthesis.refusals.front();
        return out;
    }

    KiCadEditSet edits;
    for (std::size_t zi = 0; zi < out.synthesis.zones.size(); ++zi) {
        KiCadZone kz = planned_zone_to_kicad(out.synthesis.zones[zi], zi);
        if (const KiCadNet* kn = base_pcb.find_net(kz.net_name)) kz.net_id = kn->id;
        edits.add_zones.push_back(std::move(kz));
    }
    for (const auto& cl : out.synthesis.transfer_clusters) {
        for (const Vec2& pos_dsn : cl.via_positions_dsn) {
            KiCadVia kv;
            kv.position_um = {pos_dsn.x, -pos_dsn.y};
            kv.size_um = cl.via_diameter_um;
            kv.drill_um = cl.via_drill_um;
            kv.via_type = "through";
            kv.start_layer = board.layers.front().name;
            kv.end_layer = board.layers.back().name;
            kv.net_name = cl.net_name;
            if (const KiCadNet* kn = base_pcb.find_net(cl.net_name)) kv.net_id = kn->id;
            edits.add_vias.push_back(std::move(kv));
        }
    }

    const std::string candidate_text = base_pcb.write_with_edits(edits);
    const KiCadPcb candidate_pcb = read_kicad_pcb(candidate_text);

    KiCadPcb refilled_pcb = candidate_pcb;
    if (refill_fn) {
        std::string refill_err;
        if (!refill_fn(candidate_pcb, refilled_pcb, refill_err)) {
            out.rolled_back = true;
            out.rollback_reason = refill_err.empty() ? "zone refill failed" : refill_err;
            out.resulting_pcb = base_pcb;
            return out;
        }
    }

    out.audit = audit_power_stage_pours(refilled_pcb, out.synthesis.families, rules);
    if (!out.audit.passed) {
        out.rolled_back = true;
        out.rollback_reason = out.audit.findings.empty()
                                  ? "post-refill power-stage audit failed"
                                  : (std::string(power_stage_audit_code_name(out.audit.findings.front().code)) +
                                     ": " + out.audit.findings.front().detail);
        out.resulting_pcb = base_pcb;
        return out;
    }

    out.applied = true;
    out.resulting_pcb = std::move(refilled_pcb);
    return out;
}

}  // namespace kr
