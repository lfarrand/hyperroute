// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Congestion-aware global router over a coarse capacity graph (plan item 11).
#include "global_router.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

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
    // Deduplicate undirected planar edges and via sites per net so retraced stems from
    // independently searched waypoint legs are counted once on both add and rip-up.
    std::vector<std::size_t> ex, ey, ev;
    for (const auto& path : r.pad_paths) {
        for (std::size_t k = 0; k + 1 < path.size(); ++k) {
            const int u = path[k], v = path[k + 1];
            const int lu = u / cl, yu = (u % cl) / g_.nx, xu = u % g_.nx;
            const int lv = v / cl, yv = (v % cl) / g_.nx, xv = v % g_.nx;
            if (lu != lv) {
                ev.push_back(g_.cidx(xu, yu));
            } else if (xu != xv) {
                ex.push_back(g_.nidx(lu, std::min(xu, xv), yu));
            } else if (yu != yv) {
                ey.push_back(g_.nidx(lu, xu, std::min(yu, yv)));
            }
        }
    }
    auto apply = [](std::vector<std::size_t>& ids, std::vector<float>& arr, float delta) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (std::size_t idx : ids) arr[idx] = std::max(0.0f, arr[idx] + delta);
    };
    apply(ex, usage_x_, td);
    apply(ey, usage_y_, td);
    apply(ev, usage_v_, vd);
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
                                     std::vector<int>& path, long long& expansions, const std::function<bool()>& stop,
                                     const GlobalNetInput* guidance,
                                     const std::vector<std::vector<Vec2>>* bus_neighbors, bool guide_reverse) {
    path.clear();
    if (sources.empty() || goals.empty() || (stop && stop())) return false;
    const int nx = g_.nx, ny = g_.ny, nl = g_.nl;
    const int cl = nx * ny;
    const bool has_guidance = guidance != nullptr &&
                              (guidance->preferred_layer >= 0 ||
                               (guidance->guide != nullptr && !guidance->guide->pts_um.empty()) ||
                               (guidance->bus_cluster != nullptr && guidance->bus_member_index >= 0 &&
                                static_cast<std::size_t>(guidance->bus_member_index) <
                                    guidance->bus_cluster->members.size()));
    GuideCorridorOptions eff_guide_opt;
    if (has_guidance && guidance->guide != nullptr) {
        eff_guide_opt = guidance->guide_opt;
        if (eff_guide_opt.mode == GuideCorridorMode::Hard) {
            eff_guide_opt.hard_limit_um = std::max(eff_guide_opt.hard_limit_um, 0.75 * std::max(1.0, g_.cell_um));
        }
    }
    const std::vector<std::vector<Vec2>> empty_neighbors;
    auto guidance_extra = [&](int l, int ux, int uy, int vx, int vy, bool term) -> float {
        if (!has_guidance) return 0.0f;
        float extra = 0.0f;
        if (guidance->preferred_layer >= 0 && l != guidance->preferred_layer) {
            extra += 0.35f;
        }
        if (guidance->guide != nullptr && !guidance->guide->pts_um.empty()) {
            const Vec2 prev_pos = g_.cell_center_um(ux, uy);
            const Vec2 next_pos = g_.cell_center_um(vx, vy);
            GuideCorridorScore gs;
            if (!guide_reverse) {
                gs = evaluate_guide_step_cost(prev_pos, next_pos, *guidance->guide, eff_guide_opt);
            } else {
                const GuideCorridorScore prev_s = evaluate_guide_corridor_cost(prev_pos, *guidance->guide, eff_guide_opt);
                gs = evaluate_guide_corridor_cost(next_pos, *guidance->guide, eff_guide_opt);
                if (gs.allowed && !guidance->guide->closed && gs.along_um > prev_s.along_um + 1e-4) {
                    gs.penalty += (gs.along_um - prev_s.along_um) * eff_guide_opt.backtrack_weight_per_um;
                }
            }
            if (!gs.allowed && !term) return -1.0f;
            if (gs.allowed && gs.penalty > 0.0) extra += static_cast<float>(std::min(gs.penalty, 1e6));
        }
        if (guidance->bus_cluster != nullptr && guidance->bus_member_index >= 0 &&
            static_cast<std::size_t>(guidance->bus_member_index) < guidance->bus_cluster->members.size()) {
            const Vec2 next_pos = g_.cell_center_um(vx, vy);
            const BusMember& mem = guidance->bus_cluster->members[static_cast<std::size_t>(guidance->bus_member_index)];
            const double attr = bus_neighbour_attraction_cost(
                next_pos, mem, *guidance->bus_cluster, bus_neighbors ? *bus_neighbors : empty_neighbors,
                guidance->bus_attraction);
            if (attr > 0.0) extra += static_cast<float>(std::min(attr, 1e5));
        }
        return extra;
    };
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
            if (sc >= 0.0f) {
                const float gex = guidance_extra(l, x, y, x + 1, y, term);
                if (gex >= 0.0f) relax(nb, gu + sc + gex, x + 1, y);
            }
        }
        if (x - 1 >= wx0) {
            const int nb = u - 1;
            const std::size_t ei = static_cast<std::size_t>(nb);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(hstep, g_.cap_x[ei], usage_x_[ei] + base_x_[ei], track_demand, hist_x_[ei], pres, term);
            if (sc >= 0.0f) {
                const float gex = guidance_extra(l, x, y, x - 1, y, term);
                if (gex >= 0.0f) relax(nb, gu + sc + gex, x - 1, y);
            }
        }
        if (y + 1 <= wy1) {
            const int nb = u + nx;
            const std::size_t ei = static_cast<std::size_t>(u);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(vstep, g_.cap_y[ei], usage_y_[ei] + base_y_[ei], track_demand, hist_y_[ei], pres, term);
            if (sc >= 0.0f) {
                const float gex = guidance_extra(l, x, y, x, y + 1, term);
                if (gex >= 0.0f) relax(nb, gu + sc + gex, x, y + 1);
            }
        }
        if (y - 1 >= wy0) {
            const int nb = u - nx;
            const std::size_t ei = static_cast<std::size_t>(nb);
            const bool term = from_src || goal_[static_cast<std::size_t>(nb)] == goal_gen_;
            const float sc = edge_step_cost(vstep, g_.cap_y[ei], usage_y_[ei] + base_y_[ei], track_demand, hist_y_[ei], pres, term);
            if (sc >= 0.0f) {
                const float gex = guidance_extra(l, x, y, x, y - 1, term);
                if (gex >= 0.0f) relax(nb, gu + sc + gex, x, y - 1);
            }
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
                                 long long& expansions, const std::function<bool()>& stop,
                                 const GlobalNetInput* guidance,
                                 const std::vector<std::vector<Vec2>>* bus_neighbors, bool guide_reverse) {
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
    if (guidance != nullptr && guidance->guide != nullptr && g_.cell_um > 1e-6) {
        const double max_x = static_cast<double>(nx - 1);
        const double max_y = static_cast<double>(ny - 1);
        const double step_x = static_cast<double>(std::max(1, g_.cell_step_x));
        const double step_y = static_cast<double>(std::max(1, g_.cell_step_y));
        for (const Vec2& pt : guidance->guide->pts_um) {
            if (!std::isfinite(pt.x) || !std::isfinite(pt.y)) continue;
            const double raw_x = (g_.fine_g > 0.0)
                                     ? std::floor((pt.x - g_.origin_x) / g_.fine_g + 0.5) / step_x
                                     : std::floor(pt.x / g_.cell_um);
            const double raw_y = (g_.fine_g > 0.0)
                                     ? std::floor((pt.y - g_.origin_y) / g_.fine_g + 0.5) / step_y
                                     : std::floor(pt.y / g_.cell_um);
            if (!std::isfinite(raw_x) || !std::isfinite(raw_y)) continue;
            const int gx = static_cast<int>(std::clamp(std::floor(raw_x), 0.0, max_x));
            const int gy = static_cast<int>(std::clamp(std::floor(raw_y), 0.0, max_y));
            bx0 = std::min(bx0, gx);
            bx1 = std::max(bx1, gx);
            by0 = std::min(by0, gy);
            by1 = std::max(by1, gy);
        }
    }
    const int span = std::max(bx1 - bx0, by1 - by0);
    const int margin = std::max(8, span / 2);
    const int wx0 = std::max(0, bx0 - margin), wy0 = std::max(0, by0 - margin);
    const int wx1 = std::min(nx - 1, bx1 + margin), wy1 = std::min(ny - 1, by1 + margin);
    if (search_coarse_win(sources, goals, track_demand, via_demand, allow_via, pres, wx0, wy0, wx1, wy1, path, expansions,
                          stop, guidance, bus_neighbors, guide_reverse))
        return true;
    if ((stop && stop()) || (wx0 == 0 && wy0 == 0 && wx1 == nx - 1 && wy1 == ny - 1)) return false;
    return search_coarse_win(sources, goals, track_demand, via_demand, allow_via, pres, 0, 0, nx - 1, ny - 1, path,
                             expansions, stop, guidance, bus_neighbors, guide_reverse);
}

std::vector<Vec2> GlobalRouter::route_to_polyline_um(const GlobalNetRoute& r) const {
    std::vector<Vec2> pts;
    const int cl = g_.nx * g_.ny;
    if (cl <= 0) return pts;
    for (const auto& p : r.pad_paths) {
        if (p.size() < 2) continue;
        for (int nd : p) {
            if (nd < 0 || static_cast<std::size_t>(nd) >= g_.node_count()) continue;
            const int rem = nd % cl;
            const Vec2 pos = g_.cell_center_um(rem % g_.nx, rem / g_.nx);
            if (pts.empty() || norm(pos - pts.back()) > 1e-3) pts.push_back(pos);
        }
    }
    return pts;
}

long long GlobalRouter::route_one_net(const GlobalNetInput& in, GlobalNetRoute& out, float pres,
                                      const std::function<bool()>& stop,
                                      const std::vector<std::vector<Vec2>>* bus_neighbors) {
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
    std::vector<uint8_t> wp_used(in.waypoint_conns.size(), 0);
    auto same_group = [&](int a, int b) {
        if (a < 0 || b < 0 || static_cast<std::size_t>(a) >= np || static_cast<std::size_t>(b) >= np) return false;
        if (a == b) return true;
        return groups && in.pad_rep[static_cast<std::size_t>(a)] >= 0 &&
               in.pad_rep[static_cast<std::size_t>(a)] == in.pad_rep[static_cast<std::size_t>(b)];
    };
    auto pad_in_tree = [&](int p) {
        return p >= 0 && static_cast<std::size_t>(p) < np && in_tree[static_cast<std::size_t>(p)] != 0;
    };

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

        // If an ordered RND waypoint chain connects `best` to the current tree, route sequentially
        // through its ordered portal cells so displaced portals act as true intermediate waypoints
        // rather than optional spurs. Unmatched chains remain unused until their own endpoint is
        // routed.
        int match_wi = -1;
        bool orient_forward = true;
        const int best_i = static_cast<int>(best);
        for (std::size_t wi = 0; wi < in.waypoint_conns.size(); ++wi) {
            if (wp_used[wi] || in.waypoint_conns[wi].portal_cells.empty()) continue;
            const auto& wc = in.waypoint_conns[wi];
            if (same_group(wc.pad_a, best_i) && pad_in_tree(wc.pad_b)) {
                match_wi = static_cast<int>(wi);
                orient_forward = true;
                break;
            }
            if (same_group(wc.pad_b, best_i) && pad_in_tree(wc.pad_a)) {
                match_wi = static_cast<int>(wi);
                orient_forward = false;
                break;
            }
        }

        std::vector<int> path;
        bool ok = false;
        if (match_wi >= 0) {
            wp_used[static_cast<std::size_t>(match_wi)] = 1;
            std::vector<int> wps = in.waypoint_conns[static_cast<std::size_t>(match_wi)].portal_cells;
            if (!orient_forward) std::reverse(wps.begin(), wps.end());
            std::vector<int> cur_src = src;
            std::vector<int> stitched;
            bool chain_ok = true;
            auto append_leg = [&](const std::vector<int>& leg) {
                const std::size_t start = (!stitched.empty() && !leg.empty() && stitched.back() == leg.front()) ? 1 : 0;
                stitched.insert(stitched.end(), leg.begin() + static_cast<std::ptrdiff_t>(start), leg.end());
            };
            for (int wp : wps) {
                std::vector<int> leg;
                const std::vector<int> wp_goal{wp};
                if (!search_coarse(cur_src, wp_goal, in.track_demand, in.via_demand, in.allow_via, pres, leg,
                                   expansions, stop, &in, bus_neighbors, !orient_forward) ||
                    leg.empty()) {
                    chain_ok = false;
                    break;
                }
                append_leg(leg);
                cur_src = wp_goal;
            }
            if (chain_ok) {
                std::vector<int> leg;
                if (!search_coarse(cur_src, tree_cells, in.track_demand, in.via_demand, in.allow_via, pres, leg,
                                   expansions, stop, &in, bus_neighbors, !orient_forward) ||
                    leg.empty()) {
                    chain_ok = false;
                } else {
                    append_leg(leg);
                }
            }
            if (chain_ok && !stitched.empty()) {
                path = std::move(stitched);
                ok = true;
            }
        }
        if (!ok && (!stop || !stop())) {
            ok = search_coarse(src, tree_cells, in.track_demand, in.via_demand, in.allow_via, pres, path, expansions,
                               stop, &in, bus_neighbors, false);
        }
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
        std::unordered_map<int, std::vector<std::pair<int, std::vector<Vec2>>>> cluster_paths;
        if (pass > 0) {
            for (int idx : order) {
                const std::size_t ui = static_cast<std::size_t>(idx);
                if (ui < nets.size() && nets[ui].bus_cluster != nullptr) {
                    auto poly = route_to_polyline_um(routes_[ui]);
                    if (!poly.empty()) {
                        cluster_paths[nets[ui].bus_cluster->cluster_id].push_back({nets[ui].net_id, std::move(poly)});
                    }
                }
            }
        }
        for (int idx : todo) {
            if (stop && stop()) break;
            const std::size_t ui = static_cast<std::size_t>(idx);
            if (ui >= nets.size()) continue;
            if (pass > 0) add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, -1.0f);
            std::vector<std::vector<Vec2>> siblings;
            if (nets[ui].bus_cluster != nullptr) {
                const auto it = cluster_paths.find(nets[ui].bus_cluster->cluster_id);
                if (it != cluster_paths.end()) {
                    for (const auto& [nid, poly] : it->second) {
                        if (nid != nets[ui].net_id && !poly.empty()) siblings.push_back(poly);
                    }
                }
            }
            total_exp += route_one_net(nets[ui], routes_[ui], pres, stop, siblings.empty() ? nullptr : &siblings);
            add_route_usage(routes_[ui], nets[ui].track_demand, nets[ui].via_demand, +1.0f);
            if (nets[ui].bus_cluster != nullptr) {
                auto poly = route_to_polyline_um(routes_[ui]);
                auto& vec = cluster_paths[nets[ui].bus_cluster->cluster_id];
                bool updated = false;
                for (auto& [nid, existing] : vec) {
                    if (nid == nets[ui].net_id) {
                        existing = std::move(poly);
                        updated = true;
                        break;
                    }
                }
                if (!updated && !poly.empty()) vec.push_back({nets[ui].net_id, std::move(poly)});
            }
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
                                  const std::vector<uint8_t>* congested, bool force_guided, bool tight_corridor) {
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
        const int rad = tight_corridor
                            ? (is_end ? std::min(widen_r, 1) : 0)
                            : ((!adaptive || is_end || is_via || is_hot) ? widen_r : 0);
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
    return (marked > 0 && force_guided) ? 1 : marked;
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

void GridRouter::ensure_rnd_decomp() {
    if (rnd_decomp_ready_) return;
    rnd_decomp_ready_ = true;
    if (!opt_.rnd_decompose || spec_master_ || out_of_time()) return;
    RndOptions ropt;
    ropt.force_enable = opt_.rnd_force_enable;
    RouterOptions rnd_ro = raw_opt_;
    std::set<std::string> skip_seen(rnd_ro.skip_nets.begin(), rnd_ro.skip_nets.end());
    for (std::size_t i = 0; i < plans_.size() && i < b_.nets.size(); ++i) {
        if (plans_[i].not_selected && skip_seen.insert(b_.nets[i].name).second)
            rnd_ro.skip_nets.push_back(b_.nets[i].name);
    }
    rnd_decomp_ = decompose_board_rnd(b_, rnd_ro, ropt, [this]() { return out_of_time(); });
}

long long GridRouter::RndGlobalRouter::route_all(const std::vector<detail::GlobalNetInput>& nets,
                                                 const std::vector<int>& order, int max_passes,
                                                 const std::function<bool()>& stop) {
    if (!owner || !owner->opt_.rnd_decompose) {
        use_rnd_inputs = false;
        return base.route_all(nets, order, max_passes, stop);
    }
    owner->ensure_rnd_decomp();
    owner->phase_open_.rnd_regions = owner->rnd_decomp_.tree.leaf_count;
    owner->phase_open_.rnd_portals_placed = static_cast<int>(owner->rnd_decomp_.portals.size());
    if (!owner->rnd_decomp_.activated || owner->rnd_decomp_.portals.empty() || owner->cf_ <= 0 || !base.ready() ||
        (stop && stop())) {
        use_rnd_inputs = false;
        return base.route_all(nets, order, max_passes, stop);
    }

    const detail::GlobalGraph& g = base.graph();
    std::vector<std::vector<const RndConnection*>> net_conns(owner->b_.nets.size());
    for (const auto& conn : owner->rnd_decomp_.connections) {
        if (conn.kind == RndConnKind::PortalSplit && !conn.portal_ids.empty() && conn.net >= 0 &&
            static_cast<std::size_t>(conn.net) < net_conns.size()) {
            net_conns[static_cast<std::size_t>(conn.net)].push_back(&conn);
        }
    }

    rnd_inputs = nets;
    for (std::size_t ui = 0; ui < nets.size(); ++ui) {
        const int nid = nets[ui].net_id;
        if (nid < 0 || static_cast<std::size_t>(nid) >= net_conns.size()) continue;
        const auto& conns = net_conns[static_cast<std::size_t>(nid)];
        if (conns.empty()) continue;

        const auto& net_pads = owner->b_.nets[static_cast<std::size_t>(nid)].pads;
        std::unordered_map<int, int> pad_to_local;
        pad_to_local.reserve(net_pads.size());
        for (std::size_t k = 0; k < net_pads.size(); ++k) pad_to_local[net_pads[k]] = static_cast<int>(k);

        for (const RndConnection* rc : conns) {
            auto ita = pad_to_local.find(rc->pad_a);
            auto itb = pad_to_local.find(rc->pad_b);
            if (ita == pad_to_local.end() || itb == pad_to_local.end()) continue;
            detail::GlobalWaypointConn wc;
            wc.pad_a = ita->second;
            wc.pad_b = itb->second;
            for (int pid : rc->portal_ids) {
                if (pid < 0 || static_cast<std::size_t>(pid) >= owner->rnd_decomp_.portals.size()) continue;
                const RndPortal& pt = owner->rnd_decomp_.portals[static_cast<std::size_t>(pid)];
                const int px = std::clamp(owner->to_cx(pt.pos.x) / owner->cf_, 0, g.nx - 1);
                const int py = std::clamp(owner->to_cy(pt.pos.y) / owner->cf_, 0, g.ny - 1);
                const int pl = std::clamp(pt.layer, 0, g.nl - 1);
                const int pnode = static_cast<int>(g.nidx(pl, px, py));
                if (wc.portal_cells.empty() || wc.portal_cells.back() != pnode) wc.portal_cells.push_back(pnode);
            }
            if (!wc.portal_cells.empty()) rnd_inputs[ui].waypoint_conns.push_back(std::move(wc));
        }
    }

    use_rnd_inputs = true;
    return base.route_all(rnd_inputs, order, max_passes, stop);
}

long long GridRouter::RndGlobalRouter::replan(const std::vector<detail::GlobalNetInput>& nets,
                                              const std::vector<int>& replan_indices,
                                              const std::vector<float>& base_x, const std::vector<float>& base_y,
                                              const std::vector<float>& base_v, int max_passes,
                                              const std::function<bool()>& stop) {
    if (!use_rnd_inputs || rnd_inputs.size() != nets.size()) {
        return base.replan(nets, replan_indices, base_x, base_y, base_v, max_passes, stop);
    }
    return base.replan(rnd_inputs, replan_indices, base_x, base_y, base_v, max_passes, stop);
}

}  // namespace kr::grid_router
