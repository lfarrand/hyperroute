// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Congestion-aware global router over a coarse capacity graph (plan item 11).
#include "global_router.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "router_internal.hpp"
#include "search_memo.hpp"

namespace kr::detail {

namespace {

inline float edge_step_cost(float base_step, float cap, float load, float demand, float hist, float pres, bool terminal_edge) {
    if (cap < 0.0f) return -1.0f;
    if (cap <= 0.0f) {
        const float mult = (1.0f + hist) * (1.0f + pres * (1.0f + load + demand));
        return base_step * (terminal_edge ? 2.0f : 30.0f) * mult;
    }
    const float next = load + demand;
    const float inv_cap = 1.0f / std::max(1.0f, cap);
    const float over = next > cap ? (next - cap) * inv_cap : 0.0f;
    const float util = std::min(next * inv_cap, 1.0f);
    const float mult = (1.0f + hist) * (1.0f + 0.10f * util + pres * over * (1.0f + over));
    return base_step * mult;
}

}  // namespace

GlobalGraph GlobalGraph::coarsen(const GlobalGraph& lower, int fx, int fy) {
    GlobalGraph out;
    if (lower.empty() || fx < 1 || fy < 1) return out;
    if (lower.cap_x.size() < lower.node_count() || lower.cap_y.size() < lower.node_count() ||
        lower.cap_v.size() < lower.plane_cells())
        return out;
    out.nl = lower.nl;
    out.nx = (lower.nx + fx - 1) / fx;
    out.ny = (lower.ny + fy - 1) / fy;
    out.cell_step_x = fx;
    out.cell_step_y = fy;
    out.child_nx = lower.nx;
    out.child_ny = lower.ny;
    out.cell_um = lower.cell_um * std::sqrt(static_cast<double>(fx) * static_cast<double>(fy));
    out.via_cost = std::max(1.0f, lower.via_cost / std::max(1.0f, 0.5f * static_cast<float>(fx + fy)));
    out.layer_h_cost = lower.layer_h_cost;
    out.layer_v_cost = lower.layer_v_cost;

    const std::size_t n = out.node_count();
    const std::size_t p = out.plane_cells();
    out.cap_x.assign(n, -1.0f);
    out.cap_y.assign(n, -1.0f);
    out.cap_v.assign(p, 0.0f);

    for (int l = 0; l < out.nl; ++l) {
        for (int Y = 0; Y < out.ny; ++Y) {
            const int y0 = Y * fy;
            const int y1 = std::min(lower.ny - 1, (Y + 1) * fy - 1);
            for (int X = 0; X < out.nx; ++X) {
                const int x0 = X * fx;
                const int x1 = std::min(lower.nx - 1, (X + 1) * fx - 1);
                if (X + 1 < out.nx) {
                    bool any_open = false;
                    float sum = 0.0f;
                    for (int y = y0; y <= y1; ++y) {
                        const float c = lower.cap_x[lower.nidx(l, x1, y)];
                        if (c >= 0.0f) {
                            any_open = true;
                            sum += c;
                        }
                    }
                    out.cap_x[out.nidx(l, X, Y)] = any_open ? sum : -1.0f;
                }
                if (Y + 1 < out.ny) {
                    bool any_open = false;
                    float sum = 0.0f;
                    for (int x = x0; x <= x1; ++x) {
                        const float c = lower.cap_y[lower.nidx(l, x, y1)];
                        if (c >= 0.0f) {
                            any_open = true;
                            sum += c;
                        }
                    }
                    out.cap_y[out.nidx(l, X, Y)] = any_open ? sum : -1.0f;
                }
            }
        }
    }
    for (int Y = 0; Y < out.ny; ++Y) {
        const int y0 = Y * fy;
        const int y1 = std::min(lower.ny - 1, (Y + 1) * fy - 1);
        for (int X = 0; X < out.nx; ++X) {
            const int x0 = X * fx;
            const int x1 = std::min(lower.nx - 1, (X + 1) * fx - 1);
            float sum = 0.0f;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) sum += std::max(0.0f, lower.cap_v[lower.cidx(x, y)]);
            out.cap_v[out.cidx(X, Y)] = sum;
        }
    }
    return out;
}

void GlobalRouter::init(GlobalGraph g) {
    g_ = std::move(g);
    const std::size_t n = g_.node_count();
    const std::size_t p = g_.plane_cells();
    usage_x_.assign(n, 0.0f);
    usage_y_.assign(n, 0.0f);
    usage_v_.assign(p, 0.0f);
    base_x_.assign(n, 0.0f);
    base_y_.assign(n, 0.0f);
    base_v_.assign(p, 0.0f);
    hist_x_.assign(n, 0.0f);
    hist_y_.assign(n, 0.0f);
    hist_v_.assign(p, 0.0f);
    routes_.clear();
    gcost_.assign(n, 0.0f);
    parent_.assign(n, -1);
    seen_.assign(n, 0);
    closed_.assign(n, 0);
    seen_gen_ = 0;
    goal_.assign(n, 0);
    goal_gen_ = 0;
    src_mark_.assign(n, 0);
    src_gen_ = 0;
}

void GlobalRouter::rebuild_usage(const std::vector<GlobalNetInput>& nets, const std::vector<int>& active_indices) {
    std::fill(usage_x_.begin(), usage_x_.end(), 0.0f);
    std::fill(usage_y_.begin(), usage_y_.end(), 0.0f);
    std::fill(usage_v_.begin(), usage_v_.end(), 0.0f);
    for (int idx : active_indices) {
        const std::size_t ui = static_cast<std::size_t>(idx);
        if (ui < nets.size() && ui < routes_.size())
            add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, +1.0f);
    }
}

void GlobalRouter::add_route_usage(const GlobalNetRoute& r, float track_demand, float via_demand, float sign) {
    const int cl = g_.nx * g_.ny;
    const float td = track_demand * sign;
    const float vd = via_demand * sign;
    for (const auto& path : r.pad_paths) {
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            const int u = path[k], v = path[k + 1];
            const int lu = u / cl, yu = (u % cl) / g_.nx, xu = u % g_.nx;
            const int lv = v / cl, yv = (v % cl) / g_.nx, xv = v % g_.nx;
            if (lu != lv) {
                const std::size_t ci = g_.cidx(xu, yu);
                usage_v_[ci] = std::max(0.0f, usage_v_[ci] + vd);
            } else if (xu != xv) {
                const int xm = std::min(xu, xv);
                const std::size_t ei = g_.nidx(lu, xm, yu);
                usage_x_[ei] = std::max(0.0f, usage_x_[ei] + td);
            } else if (yu != yv) {
                const int ym = std::min(yu, yv);
                const std::size_t ei = g_.nidx(lu, xu, ym);
                usage_y_[ei] = std::max(0.0f, usage_y_[ei] + td);
            }
        }
    }
}

bool GlobalRouter::route_has_overflow(const GlobalNetRoute& r) const {
    const int cl = g_.nx * g_.ny;
    for (const auto& path : r.pad_paths) {
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            const int u = path[k], v = path[k + 1];
            const int lu = u / cl, yu = (u % cl) / g_.nx, xu = u % g_.nx;
            const int lv = v / cl, yv = (v % cl) / g_.nx, xv = v % g_.nx;
            if (lu != lv) {
                const std::size_t ci = g_.cidx(xu, yu);
                if (usage_v_[ci] + base_v_[ci] > g_.cap_v[ci] + 1e-4f) return true;
            } else if (xu != xv) {
                const int xm = std::min(xu, xv);
                const std::size_t ei = g_.nidx(lu, xm, yu);
                if (g_.cap_x[ei] >= 0.0f && usage_x_[ei] + base_x_[ei] > g_.cap_x[ei] + 1e-4f) return true;
            } else if (yu != yv) {
                const int ym = std::min(yu, yv);
                const std::size_t ei = g_.nidx(lu, xu, ym);
                if (g_.cap_y[ei] >= 0.0f && usage_y_[ei] + base_y_[ei] > g_.cap_y[ei] + 1e-4f) return true;
            }
        }
    }
    return false;
}

double GlobalRouter::total_overflow() const {
    double ov = 0.0;
    const std::size_t n = g_.node_count();
    for (std::size_t i = 0; i < n; ++i) {
        if (g_.cap_x[i] >= 0.0f) {
            const double d = static_cast<double>(usage_x_[i] + base_x_[i]) - static_cast<double>(g_.cap_x[i]);
            if (d > 1e-4) ov += d;
        }
        if (g_.cap_y[i] >= 0.0f) {
            const double d = static_cast<double>(usage_y_[i] + base_y_[i]) - static_cast<double>(g_.cap_y[i]);
            if (d > 1e-4) ov += d;
        }
    }
    const std::size_t p = g_.plane_cells();
    for (std::size_t i = 0; i < p; ++i) {
        const double d = static_cast<double>(usage_v_[i] + base_v_[i]) - static_cast<double>(g_.cap_v[i]);
        if (d > 1e-4) ov += d;
    }
    return ov;
}

std::vector<uint8_t> GlobalRouter::congested_cells() const {
    std::vector<uint8_t> out(g_.plane_cells(), 0);
    if (g_.empty()) return out;
    auto hot = [](float load, float cap, float hist) {
        if (cap < 0.0f) return false;
        if (cap <= 0.0f) return load > 1e-4f;
        return load > cap + 1e-4f || hist > 1.5f;
    };
    for (int l = 0; l < g_.nl; ++l) {
        for (int Y = 0; Y < g_.ny; ++Y) {
            for (int X = 0; X < g_.nx; ++X) {
                const std::size_t ni = g_.nidx(l, X, Y);
                if (X + 1 < g_.nx && hot(usage_x_[ni] + base_x_[ni], g_.cap_x[ni], hist_x_[ni])) {
                    out[g_.cidx(X, Y)] = 1;
                    out[g_.cidx(X + 1, Y)] = 1;
                }
                if (Y + 1 < g_.ny && hot(usage_y_[ni] + base_y_[ni], g_.cap_y[ni], hist_y_[ni])) {
                    out[g_.cidx(X, Y)] = 1;
                    out[g_.cidx(X, Y + 1)] = 1;
                }
            }
        }
    }
    for (int Y = 0; Y < g_.ny; ++Y)
        for (int X = 0; X < g_.nx; ++X) {
            const std::size_t ci = g_.cidx(X, Y);
            if (hot(usage_v_[ci] + base_v_[ci], g_.cap_v[ci], hist_v_[ci])) out[ci] = 1;
        }
    return out;
}

void GlobalRouter::update_history(float hist_inc) {
    const std::size_t n = g_.node_count();
    for (std::size_t i = 0; i < n; ++i) {
        if (g_.cap_x[i] >= 0.0f) {
            const float ov = (usage_x_[i] + base_x_[i]) - g_.cap_x[i];
            if (ov > 1e-4f) hist_x_[i] += hist_inc * (ov / std::max(1.0f, g_.cap_x[i]));
        }
        if (g_.cap_y[i] >= 0.0f) {
            const float ov = (usage_y_[i] + base_y_[i]) - g_.cap_y[i];
            if (ov > 1e-4f) hist_y_[i] += hist_inc * (ov / std::max(1.0f, g_.cap_y[i]));
        }
    }
    const std::size_t p = g_.plane_cells();
    for (std::size_t i = 0; i < p; ++i) {
        const float ov = (usage_v_[i] + base_v_[i]) - g_.cap_v[i];
        if (ov > 1e-4f) hist_v_[i] += hist_inc * (ov / std::max(1.0f, g_.cap_v[i]));
    }
}

bool GlobalRouter::search_coarse_win(const std::vector<int>& sources, const std::vector<int>& goals, float track_demand,
                                     float via_demand, bool allow_via, float pres, int wx0, int wy0, int wx1, int wy1,
                                     std::vector<int>& path, long long& expansions, const std::function<bool()>& stop) {
    path.clear();
    if (sources.empty() || goals.empty() || (stop && stop())) return false;
    const int nx = g_.nx, ny = g_.ny, nl = g_.nl;
    const int cl = nx * ny;
    if (++goal_gen_ == 0) {
        std::fill(goal_.begin(), goal_.end(), 0);
        goal_gen_ = 1;
    }
    if (++src_gen_ == 0) {
        std::fill(src_mark_.begin(), src_mark_.end(), 0);
        src_gen_ = 1;
    }
    int gx0 = nx, gy0 = ny, gx1 = -1, gy1 = -1;
    for (int gn : goals) {
        if (gn < 0 || static_cast<std::size_t>(gn) >= g_.node_count()) continue;
        const int rem = gn % cl;
        const int gx = rem % nx, gy = rem / nx;
        if (gx < wx0 || gx > wx1 || gy < wy0 || gy > wy1) continue;
        goal_[static_cast<std::size_t>(gn)] = goal_gen_;
        gx0 = std::min(gx0, gx);
        gx1 = std::max(gx1, gx);
        gy0 = std::min(gy0, gy);
        gy1 = std::max(gy1, gy);
    }
    if (gx1 < gx0) return false;

    if (++seen_gen_ == 0) {
        std::fill(seen_.begin(), seen_.end(), 0);
        std::fill(closed_.begin(), closed_.end(), 0);
        seen_gen_ = 1;
    }
    // Weighted Manhattan heuristic (1.5x): global routing produces approximate congestion-aware
    // corridors, and a modest weight prevents high-pres A* from degrading to full-board Dijkstra.
    constexpr float kHeurW = 1.5f;
    auto h = [gx0, gy0, gx1, gy1](int x, int y) -> float {
        const int dx = x < gx0 ? gx0 - x : (x > gx1 ? x - gx1 : 0);
        const int dy = y < gy0 ? gy0 - y : (y > gy1 ? y - gy1 : 0);
        return kHeurW * static_cast<float>(dx + dy);
    };

    heap_.clear();
    for (int sn : sources) {
        if (sn < 0 || static_cast<std::size_t>(sn) >= g_.node_count()) continue;
        const int rem = sn % cl;
        const int sx = rem % nx, sy = rem / nx;
        if (sx < wx0 || sx > wx1 || sy < wy0 || sy > wy1) continue;
        src_mark_[static_cast<std::size_t>(sn)] = src_gen_;
        if (goal_[static_cast<std::size_t>(sn)] == goal_gen_) {
            path.push_back(sn);
            return true;
        }
        if (seen_[static_cast<std::size_t>(sn)] == seen_gen_) continue;
        seen_[static_cast<std::size_t>(sn)] = seen_gen_;
        gcost_[static_cast<std::size_t>(sn)] = 0.0f;
        parent_[static_cast<std::size_t>(sn)] = -1;
        heap_.push(heap_key(h(sx, sy), sn));
    }

    const float vc_base = g_.via_cost;
    int found = -1;
    while (!heap_.empty()) {
        if (stop && (expansions & 1023) == 0 && stop()) return false;
        const uint64_t top = heap_.pop();
        const int u = heap_node(top);
        if (closed_[static_cast<std::size_t>(u)] == seen_gen_) continue;
        closed_[static_cast<std::size_t>(u)] = seen_gen_;
        const int l = u / cl;
        const int rem = u % cl;
        const int y = rem / nx, x = rem % nx;
        const float gu = gcost_[static_cast<std::size_t>(u)];
        ++expansions;
        if (goal_[static_cast<std::size_t>(u)] == goal_gen_) {
            found = u;
            break;
        }
        const bool from_src = src_mark_[static_cast<std::size_t>(u)] == src_gen_;
        const float hstep = static_cast<std::size_t>(l) < g_.layer_h_cost.size() ? g_.layer_h_cost[static_cast<std::size_t>(l)] : 1.0f;
        const float vstep = static_cast<std::size_t>(l) < g_.layer_v_cost.size() ? g_.layer_v_cost[static_cast<std::size_t>(l)] : 1.0f;

        auto relax = [&](int nb, float ng, int nx_c, int ny_c) {
            const std::size_t bi = static_cast<std::size_t>(nb);
            if (closed_[bi] == seen_gen_) return;
            if (seen_[bi] == seen_gen_ && ng >= gcost_[bi]) return;
            seen_[bi] = seen_gen_;
            gcost_[bi] = ng;
            parent_[bi] = u;
            heap_.push(heap_key(ng + h(nx_c, ny_c), nb));
        };

        // 4 planar neighbors: +X, -X, +Y, -Y.
        if (x + 1 <= wx1) {
            const int nb = u + 1;
            const std::size_t ei = static_cast<std::size_t>(u);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(hstep, g_.cap_x[ei], usage_x_[ei] + base_x_[ei], track_demand, hist_x_[ei], pres, term);
            if (sc >= 0.0f) relax(nb, gu + sc, x + 1, y);
        }
        if (x - 1 >= wx0) {
            const int nb = u - 1;
            const std::size_t ei = static_cast<std::size_t>(nb);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(hstep, g_.cap_x[ei], usage_x_[ei] + base_x_[ei], track_demand, hist_x_[ei], pres, term);
            if (sc >= 0.0f) relax(nb, gu + sc, x - 1, y);
        }
        if (y + 1 <= wy1) {
            const int nb = u + nx;
            const std::size_t ei = static_cast<std::size_t>(u);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(vstep, g_.cap_y[ei], usage_y_[ei] + base_y_[ei], track_demand, hist_y_[ei], pres, term);
            if (sc >= 0.0f) relax(nb, gu + sc, x, y + 1);
        }
        if (y - 1 >= wy0) {
            const int nb = u - nx;
            const std::size_t ei = static_cast<std::size_t>(nb);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(vstep, g_.cap_y[ei], usage_y_[ei] + base_y_[ei], track_demand, hist_y_[ei], pres, term);
            if (sc >= 0.0f) relax(nb, gu + sc, x, y - 1);
        }

        // Via moves to other layers at (x, y).
        if (allow_via && nl > 1) {
            const std::size_t ci = g_.cidx(x, y);
            const float cap_v = g_.cap_v[ci];
            const bool any_goal_here = [&]() {
                for (int l2 = 0; l2 < nl; ++l2)
                    if (l2 != l && goal_[g_.nidx(l2, x, y)] == goal_gen_) return true;
                return false;
            }();
            const bool term = from_src || any_goal_here;
            const float vsc = edge_step_cost(vc_base, cap_v, usage_v_[ci] + base_v_[ci], via_demand, hist_v_[ci], pres, term);
            if (vsc >= 0.0f) {
                for (int l2 = 0; l2 < nl; ++l2) {
                    if (l2 == l) continue;
                    const int nb = static_cast<int>(g_.nidx(l2, x, y));
                    relax(nb, gu + vsc, x, y);
                }
            }
        }
    }
    if (found < 0) return false;
    for (int c = found; c >= 0; c = parent_[static_cast<std::size_t>(c)]) path.push_back(c);
    std::reverse(path.begin(), path.end());
    return true;
}

bool GlobalRouter::search_coarse(const std::vector<int>& sources, const std::vector<int>& goals, float track_demand,
                                 float via_demand, bool allow_via, float pres, std::vector<int>& path,
                                 long long& expansions, const std::function<bool()>& stop) {
    if (stop && stop()) return false;
    const int nx = g_.nx, ny = g_.ny, cl = nx * ny;
    int bx0 = nx, by0 = ny, bx1 = -1, by1 = -1;
    // Bound the coarse search around sources and nearest goals; fall back to full coarse grid if blocked.
    int sx0 = nx, sy0 = ny, sx1 = -1, sy1 = -1;
    for (int s : sources) {
        if (s < 0 || static_cast<std::size_t>(s) >= g_.node_count()) continue;
        const int rem = s % cl;
        const int x = rem % nx, y = rem / nx;
        sx0 = std::min(sx0, x);
        sx1 = std::max(sx1, x);
        sy0 = std::min(sy0, y);
        sy1 = std::max(sy1, y);
    }
    if (sx1 < sx0) return false;
    bx0 = sx0;
    by0 = sy0;
    bx1 = sx1;
    by1 = sy1;
    int best_gd = nx + ny + 1;
    int near_gx = sx0, near_gy = sy0;
    for (int gn : goals) {
        if (gn < 0 || static_cast<std::size_t>(gn) >= g_.node_count()) continue;
        const int rem = gn % cl;
        const int gx = rem % nx, gy = rem / nx;
        const int dx = gx < sx0 ? sx0 - gx : (gx > sx1 ? gx - sx1 : 0);
        const int dy = gy < sy0 ? sy0 - gy : (gy > sy1 ? gy - sy1 : 0);
        if (dx + dy < best_gd) {
            best_gd = dx + dy;
            near_gx = gx;
            near_gy = gy;
        }
    }
    if (best_gd > nx + ny) return false;
    bx0 = std::min(bx0, near_gx);
    bx1 = std::max(bx1, near_gx);
    by0 = std::min(by0, near_gy);
    by1 = std::max(by1, near_gy);
    const int span = std::max(bx1 - bx0, by1 - by0);
    const int margin = std::max(8, span / 2);
    const int wx0 = std::max(0, bx0 - margin), wy0 = std::max(0, by0 - margin);
    const int wx1 = std::min(nx - 1, bx1 + margin), wy1 = std::min(ny - 1, by1 + margin);
    if (search_coarse_win(sources, goals, track_demand, via_demand, allow_via, pres, wx0, wy0, wx1, wy1, path, expansions, stop))
        return true;
    if ((stop && stop()) || (wx0 == 0 && wy0 == 0 && wx1 == nx - 1 && wy1 == ny - 1)) return false;
    return search_coarse_win(sources, goals, track_demand, via_demand, allow_via, pres, 0, 0, nx - 1, ny - 1, path, expansions, stop);
}

long long GlobalRouter::route_one_net(const GlobalNetInput& in, GlobalNetRoute& out, float pres,
                                      const std::function<bool()>& stop) {
    const std::size_t np = in.pad_cells.size();
    out.pad_paths.assign(np, {});
    out.all_cells.clear();
    out.bx0 = g_.nx;
    out.by0 = g_.ny;
    out.bx1 = -1;
    out.by1 = -1;
    if (np < 2 || in.pad_pos.size() != np || (stop && stop())) return 0;

    const bool groups = in.pad_rep.size() == np;
    auto group_cells = [&](std::size_t k) -> const std::vector<int>& {
        return groups && in.pad_rep[k] >= 0 ? in.pad_cells[static_cast<std::size_t>(in.pad_rep[k])] : in.pad_cells[k];
    };

    std::vector<uint8_t> in_tree(np, 0);
    std::vector<int> tree_cells;
    std::vector<double> near_d(np, std::numeric_limits<double>::infinity());
    auto add_tree_pt = [&](std::size_t k) {
        const double px = in.pad_pos[k].first, py = in.pad_pos[k].second;
        for (std::size_t j = 0; j < np; ++j) {
            if (in_tree[j]) continue;
            const double dx = in.pad_pos[j].first - px;
            const double dy = in.pad_pos[j].second - py;
            const double d = std::sqrt(dx * dx + dy * dy);
            if (d < near_d[j]) near_d[j] = d;
        }
    };
    auto join = [&](std::size_t k) {
        for (std::size_t m = 0; m < np; ++m) {
            const bool mate = m == k || (groups && in.pad_rep[k] >= 0 && in.pad_rep[m] == in.pad_rep[k]);
            if (!mate || in_tree[m]) continue;
            in_tree[m] = 1;
            for (int c : in.pad_cells[m]) tree_cells.push_back(c);
            add_tree_pt(m);
        }
    };

    std::size_t first = np;
    for (std::size_t k = 0; k < np; ++k)
        if (!group_cells(k).empty()) {
            first = k;
            break;
        }
    if (first == np) return 0;
    join(first);

    long long expansions = 0;
    for (;;) {
        if (stop && stop()) break;
        std::size_t best = np;
        double bd = 1e300;
        for (std::size_t k = 0; k < np; ++k) {
            if (in_tree[k]) continue;
            if (near_d[k] < bd) {
                bd = near_d[k];
                best = k;
            }
        }
        if (best == np) break;
        const std::vector<int>& src = group_cells(best);
        if (src.empty()) {
            in_tree[best] = 1;
            continue;
        }
        std::vector<int> path;
        const bool ok =
            search_coarse(src, tree_cells, in.track_demand, in.via_demand, in.allow_via, pres, path, expansions, stop);
        if (ok && !path.empty()) {
            for (int c : path) tree_cells.push_back(c);
            out.pad_paths[best] = std::move(path);
        }
        join(best);
    }

    std::sort(tree_cells.begin(), tree_cells.end());
    tree_cells.erase(std::unique(tree_cells.begin(), tree_cells.end()), tree_cells.end());
    const int cl = g_.nx * g_.ny;
    for (int c : tree_cells) {
        const int rem = c % cl;
        const int x = rem % g_.nx, y = rem / g_.nx;
        out.bx0 = std::min(out.bx0, x);
        out.bx1 = std::max(out.bx1, x);
        out.by0 = std::min(out.by0, y);
        out.by1 = std::max(out.by1, y);
    }
    out.all_cells = std::move(tree_cells);
    return expansions;
}

long long GlobalRouter::route_all(const std::vector<GlobalNetInput>& nets, const std::vector<int>& order,
                                  int max_passes, const std::function<bool()>& stop) {
    if (g_.empty() || (stop && stop())) return 0;
    std::fill(usage_x_.begin(), usage_x_.end(), 0.0f);
    std::fill(usage_y_.begin(), usage_y_.end(), 0.0f);
    std::fill(usage_v_.begin(), usage_v_.end(), 0.0f);
    std::fill(base_x_.begin(), base_x_.end(), 0.0f);
    std::fill(base_y_.begin(), base_y_.end(), 0.0f);
    std::fill(base_v_.begin(), base_v_.end(), 0.0f);
    std::fill(hist_x_.begin(), hist_x_.end(), 0.0f);
    std::fill(hist_y_.begin(), hist_y_.end(), 0.0f);
    std::fill(hist_v_.begin(), hist_v_.end(), 0.0f);
    routes_.assign(nets.size(), {});

    long long total_exp = 0;
    std::vector<int> todo = order;
    float pres = 0.5f;
    double best_ov = std::numeric_limits<double>::infinity();
    int stall = 0;

    for (int pass = 0; pass < std::max(1, max_passes) && !todo.empty(); ++pass) {
        if (stop && stop()) break;
        for (int idx : todo) {
            if (stop && stop()) break;
            const std::size_t ui = static_cast<std::size_t>(idx);
            if (ui >= nets.size()) continue;
            if (pass > 0) add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, -1.0f);
            total_exp += route_one_net(nets[ui], routes_[ui], pres, stop);
            add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, +1.0f);
        }
        rebuild_usage(nets, order);
        if (stop && stop()) break;
        const double ov = total_overflow();
        if (ov <= 1e-4) break;
        if (ov + 1e-3 < best_ov) {
            best_ov = ov;
            stall = 0;
        } else if (++stall >= 3) {
            break;
        }
        update_history(0.5f);
        pres = std::min(pres * 1.4f, 32.0f);
        todo.clear();
        for (int idx : order) {
            const std::size_t ui = static_cast<std::size_t>(idx);
            if (ui < nets.size() && route_has_overflow(routes_[ui])) todo.push_back(idx);
        }
    }
    return total_exp;
}

long long GlobalRouter::replan(const std::vector<GlobalNetInput>& nets, const std::vector<int>& replan_indices,
                               const std::vector<float>& base_x, const std::vector<float>& base_y,
                               const std::vector<float>& base_v, int max_passes, const std::function<bool()>& stop) {
    if (g_.empty() || replan_indices.empty() || (stop && stop())) return 0;
    if (base_x.size() != g_.node_count() || base_y.size() != g_.node_count() || base_v.size() != g_.plane_cells())
        return 0;
    if (routes_.size() != nets.size()) routes_.assign(nets.size(), {});
    base_x_ = base_x;
    base_y_ = base_y;
    base_v_ = base_v;
    std::fill(usage_x_.begin(), usage_x_.end(), 0.0f);
    std::fill(usage_y_.begin(), usage_y_.end(), 0.0f);
    std::fill(usage_v_.begin(), usage_v_.end(), 0.0f);
    // Decay history gently so fresh real-occupancy demand dominates while chronic hotspots stay priced.
    for (float& h : hist_x_) h *= 0.5f;
    for (float& h : hist_y_) h *= 0.5f;
    for (float& h : hist_v_) h *= 0.5f;

    // Seed current usage of the nets being replanned.
    for (int idx : replan_indices) {
        const std::size_t ui = static_cast<std::size_t>(idx);
        if (ui < nets.size()) add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, +1.0f);
    }

    long long total_exp = 0;
    std::vector<int> todo = replan_indices;
    float pres = 1.0f;
    double best_ov = std::numeric_limits<double>::infinity();
    int stall = 0;

    for (int pass = 0; pass < std::max(1, max_passes) && !todo.empty(); ++pass) {
        if (stop && stop()) break;
        for (int idx : todo) {
            if (stop && stop()) break;
            const std::size_t ui = static_cast<std::size_t>(idx);
            if (ui >= nets.size()) continue;
            add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, -1.0f);
            total_exp += route_one_net(nets[ui], routes_[ui], pres, stop);
            add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, +1.0f);
        }
        rebuild_usage(nets, replan_indices);
        if (stop && stop()) break;
        const double ov = total_overflow();
        if (ov <= 1e-4) break;
        if (ov + 1e-3 < best_ov) {
            best_ov = ov;
            stall = 0;
        } else if (++stall >= 2) {
            break;
        }
        update_history(0.5f);
        pres = std::min(pres * 1.4f, 32.0f);
        todo.clear();
        for (int idx : replan_indices) {
            const std::size_t ui = static_cast<std::size_t>(idx);
            if (ui < nets.size() && route_has_overflow(routes_[ui])) todo.push_back(idx);
        }
    }
    return total_exp;
}

int GlobalRouter::expand_corridor(const GlobalGraph& g, const std::vector<int>& coarse_path, int widen_r,
                                  std::vector<uint32_t>& mark, uint32_t gen, uint64_t& corr_hash,
                                  std::vector<uint64_t>& layer_pref, uint64_t& layer_hash, int out_child_win[4],
                                  const std::vector<uint8_t>* congested) {
    corr_hash = 0;
    layer_hash = 0;
    out_child_win[0] = out_child_win[1] = 0;
    out_child_win[2] = out_child_win[3] = -1;
    if (g.empty() || coarse_path.empty()) return 0;
    if (mark.size() < g.plane_cells() || layer_pref.size() < g.plane_cells()) return 0;

    const int cl = g.nx * g.ny;
    const uint64_t all_layers = g.nl < 64 ? ((uint64_t{1} << g.nl) - 1) : ~uint64_t{0};
    const bool adaptive = congested != nullptr && congested->size() == g.plane_cells();
    int bx0 = g.nx, by0 = g.ny, bx1 = -1, by1 = -1;
    int marked = 0;
    auto mark_cell = [&](int XX, int YY, uint64_t mask) {
        const std::size_t cc = static_cast<std::size_t>(YY) * static_cast<std::size_t>(g.nx) + static_cast<std::size_t>(XX);
        if (mark[cc] != gen) {
            mark[cc] = gen;
            layer_pref[cc] = mask;
            corr_hash += set_term(0x636f7272, cc);
            layer_hash += set_term(0x6c707265, (cc << 8) ^ (mask & 0xFFu) ^ (mask >> 8));
            ++marked;
            bx0 = std::min(bx0, XX);
            bx1 = std::max(bx1, XX);
            by0 = std::min(by0, YY);
            by1 = std::max(by1, YY);
        } else if ((layer_pref[cc] & mask) != mask) {
            const uint64_t prev = layer_pref[cc];
            layer_pref[cc] = prev | mask;
            layer_hash -= set_term(0x6c707265, (cc << 8) ^ (prev & 0xFFu) ^ (prev >> 8));
            layer_hash += set_term(0x6c707265, (cc << 8) ^ (layer_pref[cc] & 0xFFu) ^ (layer_pref[cc] >> 8));
        }
    };
    for (std::size_t pi = 0; pi < coarse_path.size(); ++pi) {
        const int c = coarse_path[pi];
        if (c < 0 || static_cast<std::size_t>(c) >= g.node_count()) continue;
        const int l = c / cl;
        const int rem = c % cl;
        const int X = rem % g.nx, Y = rem / g.nx;
        const bool is_end = (pi == 0 || pi + 1 == coarse_path.size());
        const bool is_via = (pi > 0 && (coarse_path[pi - 1] / cl) != l) ||
                            (pi + 1 < coarse_path.size() && (coarse_path[pi + 1] / cl) != l);
        const bool is_hot = adaptive && (*congested)[g.cidx(X, Y)] != 0;
        const int rad = (!adaptive || is_end || is_via || is_hot) ? widen_r : 0;
        const uint64_t lbit = (is_end || is_via || l >= 64) ? all_layers : (uint64_t{1} << l);
        for (int dy = -rad; dy <= rad; ++dy) {
            const int YY = Y + dy;
            if (YY < 0 || YY >= g.ny) continue;
            for (int dx = -rad; dx <= rad; ++dx) {
                if (rad > 0 && !is_end && (std::abs(dx) + std::abs(dy) > rad)) continue;
                const int XX = X + dx;
                if (XX < 0 || XX >= g.nx) continue;
                mark_cell(XX, YY, lbit);
            }
        }
        // Smooth 90-degree turns when an uncongested trunk runs at radius 0: include the inner
        // corner cell so 45-degree fine-grid tracks do not have to hug an outer corner.
        if (rad == 0 && pi > 0 && pi + 1 < coarse_path.size()) {
            const int prev = coarse_path[pi - 1] % cl;
            const int next = coarse_path[pi + 1] % cl;
            const int px = prev % g.nx, py = prev / g.nx;
            const int nx_p = next % g.nx, ny_p = next / g.nx;
            if (px != nx_p && py != ny_p) {
                const int cx = px + nx_p - X, cy = py + ny_p - Y;
                if (cx >= 0 && cx < g.nx && cy >= 0 && cy < g.ny) mark_cell(cx, cy, lbit);
            }
        }
    }
    if (bx1 < bx0) return 0;
    out_child_win[0] = bx0 * g.cell_step_x;
    out_child_win[1] = by0 * g.cell_step_y;
    out_child_win[2] = std::min(g.child_nx - 1, (bx1 + 1) * g.cell_step_x - 1);
    out_child_win[3] = std::min(g.child_ny - 1, (by1 + 1) * g.cell_step_y - 1);
    return marked;
}

std::vector<int> GlobalRouter::lower_cells(const GlobalGraph& g, const std::vector<int>& coarse_path, int widen_r) {
    std::vector<int> cells;
    if (g.empty() || coarse_path.empty()) return cells;
    std::vector<uint32_t> mark(g.plane_cells(), 0);
    std::vector<uint64_t> lpref(g.plane_cells(), 0);
    uint64_t ch = 0, lh = 0;
    int win[4];
    expand_corridor(g, coarse_path, widen_r, mark, 1, ch, lpref, lh, win);
    for (int Y = 0; Y < g.ny; ++Y) {
        const int y0 = Y * g.cell_step_y;
        const int y1 = std::min(g.child_ny - 1, (Y + 1) * g.cell_step_y - 1);
        for (int X = 0; X < g.nx; ++X) {
            if (mark[g.cidx(X, Y)] != 1) continue;
            const int x0 = X * g.cell_step_x;
            const int x1 = std::min(g.child_nx - 1, (X + 1) * g.cell_step_x - 1);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) cells.push_back(y * g.child_nx + x);
        }
    }
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    return cells;
}

}  // namespace kr::detail

namespace kr::grid_router {

namespace {

// Reconstruct per-real-pad coarse paths from an RND-portal-augmented GlobalNetRoute so every
// pad's corridor reaches the real pad tree through its exact-clearance RND portals.
void rebuild_rnd_net_route(const detail::GlobalNetInput& orig_in, const detail::GlobalNetRoute* raw, bool had_portals,
                           detail::GlobalNetRoute& out) {
    out = {};
    if (!raw) return;
    if (!had_portals) {
        out = *raw;
        return;
    }
    const std::size_t np = orig_in.pad_cells.size();
    out.pad_paths.assign(np, {});
    out.all_cells = raw->all_cells;
    out.bx0 = raw->bx0;
    out.by0 = raw->by0;
    out.bx1 = raw->bx1;
    out.by1 = raw->by1;
    if (np < 2 || orig_in.pad_pos.size() != np || raw->all_cells.empty()) return;

    const bool groups = orig_in.pad_rep.size() == np;
    auto group_cells = [&](std::size_t k) -> const std::vector<int>& {
        return groups && orig_in.pad_rep[k] >= 0 ? orig_in.pad_cells[static_cast<std::size_t>(orig_in.pad_rep[k])]
                                                 : orig_in.pad_cells[k];
    };

    std::unordered_map<int, std::vector<int>> adj;
    auto link = [&](int u, int v) {
        if (u == v) return;
        adj[u].push_back(v);
        adj[v].push_back(u);
    };
    for (const auto& path : raw->pad_paths) {
        for (std::size_t k = 0; k + 1 < path.size(); ++k) link(path[k], path[k + 1]);
    }
    for (std::size_t k = 0; k < np; ++k) {
        const auto& gc = group_cells(k);
        for (std::size_t j = 1; j < gc.size(); ++j) link(gc[0], gc[j]);
    }
    for (auto& [node, nbrs] : adj) {
        std::sort(nbrs.begin(), nbrs.end());
        nbrs.erase(std::unique(nbrs.begin(), nbrs.end()), nbrs.end());
    }

    std::vector<uint8_t> in_tree(np, 0);
    std::unordered_set<int> tree_set;
    std::vector<double> near_d(np, std::numeric_limits<double>::infinity());
    auto add_tree_pt = [&](std::size_t k) {
        const double px = orig_in.pad_pos[k].first, py = orig_in.pad_pos[k].second;
        for (std::size_t j = 0; j < np; ++j) {
            if (in_tree[j]) continue;
            const double dx = orig_in.pad_pos[j].first - px;
            const double dy = orig_in.pad_pos[j].second - py;
            const double d = std::sqrt(dx * dx + dy * dy);
            if (d < near_d[j]) near_d[j] = d;
        }
    };
    auto join = [&](std::size_t k) {
        for (std::size_t m = 0; m < np; ++m) {
            const bool mate = m == k || (groups && orig_in.pad_rep[k] >= 0 && orig_in.pad_rep[m] == orig_in.pad_rep[k]);
            if (!mate || in_tree[m]) continue;
            in_tree[m] = 1;
            for (int c : orig_in.pad_cells[m]) tree_set.insert(c);
            add_tree_pt(m);
        }
    };

    std::size_t first = np;
    for (std::size_t k = 0; k < np; ++k) {
        if (!group_cells(k).empty()) {
            first = k;
            break;
        }
    }
    if (first == np) return;
    join(first);

    for (;;) {
        std::size_t best = np;
        double bd = 1e300;
        for (std::size_t k = 0; k < np; ++k) {
            if (in_tree[k]) continue;
            if (near_d[k] < bd) {
                bd = near_d[k];
                best = k;
            }
        }
        if (best == np) break;
        const auto& src = group_cells(best);
        if (src.empty()) {
            in_tree[best] = 1;
            continue;
        }
        std::deque<int> q;
        std::unordered_map<int, int> parent;
        int hit = -1;
        for (int s : src) {
            if (tree_set.count(s)) {
                hit = s;
                parent[s] = -1;
                break;
            }
            if (parent.emplace(s, -1).second) q.push_back(s);
        }
        while (hit < 0 && !q.empty()) {
            const int u = q.front();
            q.pop_front();
            auto it = adj.find(u);
            if (it == adj.end()) continue;
            for (int v : it->second) {
                if (!parent.emplace(v, u).second) continue;
                if (tree_set.count(v)) {
                    hit = v;
                    break;
                }
                q.push_back(v);
            }
        }
        if (hit >= 0) {
            std::vector<int> path;
            for (int cur = hit; cur >= 0; cur = parent[cur]) path.push_back(cur);
            std::reverse(path.begin(), path.end());
            for (int c : path) tree_set.insert(c);
            out.pad_paths[best] = std::move(path);
        }
        join(best);
    }
}

}  // namespace

void GridRouter::ensure_rnd_decomp() {
    if (rnd_decomp_ready_) return;
    rnd_decomp_ready_ = true;
    if (!opt_.rnd_decompose || spec_master_ || out_of_time()) return;
    RndOptions ropt;
    ropt.force_enable = true;
    rnd_decomp_ = decompose_board_rnd(b_, raw_opt_, ropt);
}

long long GridRouter::RndGlobalRouter::route_all(const std::vector<detail::GlobalNetInput>& nets,
                                                 const std::vector<int>& order, int max_passes,
                                                 const std::function<bool()>& stop) {
    if (!owner || !owner->opt_.rnd_decompose) {
        use_rnd_routes = false;
        return base.route_all(nets, order, max_passes, stop);
    }
    owner->ensure_rnd_decomp();
    owner->phase_open_.rnd_regions = owner->rnd_decomp_.tree.leaf_count;
    owner->phase_open_.rnd_portals_placed = static_cast<int>(owner->rnd_decomp_.portals.size());
    if (!owner->rnd_decomp_.activated || owner->rnd_decomp_.portals.empty() || owner->cf_ <= 0 || !base.ready()) {
        use_rnd_routes = false;
        return base.route_all(nets, order, max_passes, stop);
    }

    const detail::GlobalGraph& g = base.graph();
    std::vector<std::vector<const RndPortal*>> net_portals(owner->b_.nets.size());
    for (const auto& pt : owner->rnd_decomp_.portals) {
        if (pt.net >= 0 && static_cast<std::size_t>(pt.net) < net_portals.size())
            net_portals[static_cast<std::size_t>(pt.net)].push_back(&pt);
    }

    aug_nets = nets;
    std::vector<uint8_t> has_portals(nets.size(), 0);
    for (std::size_t ui = 0; ui < nets.size(); ++ui) {
        const int nid = nets[ui].net_id;
        if (nid < 0 || static_cast<std::size_t>(nid) >= net_portals.size()) continue;
        const auto& pts = net_portals[static_cast<std::size_t>(nid)];
        if (pts.empty()) continue;
        for (const RndPortal* pt : pts) {
            const int px = std::clamp(owner->to_cx(pt->pos.x) / owner->cf_, 0, g.nx - 1);
            const int py = std::clamp(owner->to_cy(pt->pos.y) / owner->cf_, 0, g.ny - 1);
            const int pl = std::clamp(pt->layer, 0, g.nl - 1);
            const int pnode = static_cast<int>(g.nidx(pl, px, py));
            aug_nets[ui].pad_cells.push_back({pnode});
            aug_nets[ui].pad_pos.push_back({pt->pos.x, pt->pos.y});
            if (!aug_nets[ui].pad_rep.empty()) aug_nets[ui].pad_rep.push_back(-1);
        }
        has_portals[ui] = 1;
    }

    const long long exp = base.route_all(aug_nets, order, max_passes, stop);
    rnd_routes.assign(nets.size(), {});
    for (std::size_t ui = 0; ui < nets.size(); ++ui) {
        rebuild_rnd_net_route(nets[ui], base.route_of(ui), has_portals[ui] != 0, rnd_routes[ui]);
    }
    use_rnd_routes = true;
    return exp;
}

long long GridRouter::RndGlobalRouter::replan(const std::vector<detail::GlobalNetInput>& nets,
                                              const std::vector<int>& replan_indices,
                                              const std::vector<float>& base_x, const std::vector<float>& base_y,
                                              const std::vector<float>& base_v, int max_passes,
                                              const std::function<bool()>& stop) {
    if (!use_rnd_routes || aug_nets.size() != nets.size()) {
        return base.replan(nets, replan_indices, base_x, base_y, base_v, max_passes, stop);
    }
    const long long exp = base.replan(aug_nets, replan_indices, base_x, base_y, base_v, max_passes, stop);
    if (rnd_routes.size() != nets.size()) rnd_routes.assign(nets.size(), {});
    for (int idx : replan_indices) {
        const std::size_t ui = static_cast<std::size_t>(idx);
        if (ui >= nets.size()) continue;
        const bool had_portals = aug_nets[ui].pad_cells.size() > nets[ui].pad_cells.size();
        rebuild_rnd_net_route(nets[ui], base.route_of(ui), had_portals, rnd_routes[ui]);
    }
    return exp;
}

}  // namespace kr::grid_router
