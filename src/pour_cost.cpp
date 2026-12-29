// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "pour_cost.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <queue>
#include <utility>

#include "kr/board.hpp"
#include "kr/cross_format.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"
#include "kr/board_workflow_checks.hpp"
#include "obstacles.hpp"

namespace kr::detail {
namespace {

// Inscribe 256 chords in each quarter of a round cutout. Use sqrt for the
// subdivision so that the result does not depend on the system trig library.
void quarter(std::vector<Vec2>& pts, Vec2 center, double r, Vec2 a, Vec2 b, int depth = 8) {
    if (!depth) {
        pts.push_back(center + a * r);
        return;
    }
    const Vec2 m = (a + b) * (1.0 / norm(a + b));
    quarter(pts, center, r, a, m, depth - 1);
    quarter(pts, center, r, m, b, depth - 1);
}

std::vector<Vec2> round_cutout(const Shape& s) {
    const Vec2 end = s.kind == Shape::Kind::Circle ? s.a : s.b;
    const double length = norm(end - s.a);
    const Vec2 u = length > 0 ? (end - s.a) * (1.0 / length) : Vec2{1, 0};
    const Vec2 v{-u.y, u.x};
    std::vector<Vec2> pts;
    quarter(pts, end, s.r, v * -1, u);
    quarter(pts, end, s.r, u, v);
    pts.push_back(end + v * s.r);
    quarter(pts, s.a, s.r, v, u * -1);
    quarter(pts, s.a, s.r, u * -1, v * -1);
    pts.push_back(s.a - v * s.r);
    return pts;
}

struct Edge {
    Vec2 a, b;
    std::size_t ring;
    double x(double y) const { return a.x + (b.x - a.x) * ((y - a.y) / (b.y - a.y)); }
};

struct Region {
    int layer;
    bool inside = false;
    int holes = 0;
    bool contains() const { return inside && !holes; }
};

// Each pour has its own windows. Region zero is the board. All its outline
// polygons share the same parity bit, as in Board::inside_outline.
struct Sweep {
    std::vector<Edge> edges;
    std::vector<Region> regions{{-1}};
    struct Ring {
        std::size_t region;
        bool hole;
        bool inside = false;
    };
    std::vector<Ring> rings;
    std::vector<int> active;
    std::vector<double> covered;
    double area = 0;

    explicit Sweep(std::size_t n) : active(n), covered(n) {}

    void add(const std::vector<Vec2>& poly, bool hole = false) {
        if (poly.size() < 3) return;
        rings.push_back({regions.size() - 1, hole});
        Vec2 prev = poly.back();
        for (Vec2 p : poly) {
            if (prev.y < p.y) edges.push_back({prev, p, rings.size() - 1});
            if (p.y < prev.y) edges.push_back({p, prev, rings.size() - 1});
            prev = p;
        }
    }

    void cross_ring(std::size_t index) {
        auto& ring = rings[index];
        auto& region = regions[ring.region];
        const int old = region.contains();
        if (ring.hole) {
            ring.inside = !ring.inside;
            region.holes += ring.inside ? 1 : -1;
        } else {
            region.inside = !region.inside;
        }
        if (region.layer >= 0) active[region.layer] += int(region.contains()) - old;
    }

    void measure() {
        std::vector<double> rows;
        for (const auto& e : edges) {
            rows.push_back(e.a.y);
            rows.push_back(e.b.y);
        }
        std::sort(rows.begin(), rows.end());
        rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.a.y < b.a.y; });
        std::vector<const Edge*> live;
        std::vector<double> cuts;
        std::vector<std::pair<double, std::size_t>> events;
        auto next = edges.begin();
        for (std::size_t i = 1; i < rows.size(); ++i) {
            const double lo = rows[i - 1], hi = rows[i];
            std::erase_if(live, [lo](const Edge* e) { return e->b.y <= lo; });
            while (next != edges.end() && next->a.y <= lo) live.push_back(&*next++);

            // Split at each intersection. Between cuts, every interval width
            // is linear in y. Its value at the midpoint gives the exact area.
            cuts = {lo, hi};
            for (std::size_t j = 0; j < live.size(); ++j) {
                for (std::size_t k = 0; k < j; ++k) {
                    const double a = live[j]->x(lo) - live[k]->x(lo);
                    const double b = live[j]->x(hi) - live[k]->x(hi);
                    if ((a < 0 && b > 0) || (a > 0 && b < 0)) cuts.push_back(lo + (hi - lo) * (a / (a - b)));
                }
            }
            std::sort(cuts.begin(), cuts.end());
            for (std::size_t j = 1; j < cuts.size(); ++j) {
                if (cuts[j] == cuts[j - 1]) continue;
                const double y = std::midpoint(cuts[j - 1], cuts[j]);
                events.clear();
                for (const Edge* e : live) events.emplace_back(e->x(y), e->ring);
                std::sort(events.begin(), events.end());
                double prev = 0;
                for (auto [x, ring] : events) {
                    if (regions[0].contains()) {
                        const double part = (x - prev) * (cuts[j] - cuts[j - 1]);
                        area += part;
                        for (std::size_t l = 0; l < active.size(); ++l)
                            if (active[l]) covered[l] += part;
                    }
                    cross_ring(ring);
                    prev = x;
                }
            }
        }
    }
};

void add_native(Sweep& sweep, const Board& board, const KiCadPcb& pcb) {
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.outline_um.size() < 3) continue;
        auto outer = z.outline_um;
        for (auto& p : outer) p.y = -p.y;
        for (const auto& name : z.layers) {
            int l = board.layer_index(name);
            if (l < 0) {
                const auto* layer = pcb.find_layer(name);
                if (layer && !layer->user_name.empty()) l = board.layer_index(layer->user_name);
            }
            if (l < 0) continue;
            sweep.regions.push_back({l});
            sweep.add(outer);
            for (auto hole : z.cutouts_um) {
                for (auto& p : hole) p.y = -p.y;
                sweep.add(hole, true);
            }
        }
    }
}

constexpr double kNarrowSafetyEps = 0.05;
constexpr double kNarrowTouchTol = 0.05;
constexpr double kNarrowSqrt2 = 1.4142135623730950488;
constexpr int kNarrowMaxExpansions = 40000;
constexpr double kC10MaxDistanceUm = 12000.0;
constexpr std::size_t kC10MaxObstacles = 1024;
constexpr int kC10ProbePoints = 100000;
constexpr int kC10MaxPoints = 2000000;
constexpr int kC10NetPoints = 8000000;
constexpr double kC10MaxLattice = 4e7;
constexpr std::size_t kNarrowMaxAxisLines = 220;

double quantize_01um(double v) { return std::round(v * 10.0) * 0.1; }

bool octilinear_seg(Vec2 a, Vec2 b) {
    const double dx = std::abs(b.x - a.x);
    const double dy = std::abs(b.y - a.y);
    return dx < 0.05 || dy < 0.05 || std::abs(dx - dy) < 0.05;
}

double octilinear_dist(Vec2 a, Vec2 b) {
    const double dx = std::abs(b.x - a.x);
    const double dy = std::abs(b.y - a.y);
    const double lo = std::min(dx, dy);
    const double hi = std::max(dx, dy);
    return lo * kNarrowSqrt2 + (hi - lo);
}

struct DynItem {
    int net;
    LayerSpan span;
    Shape shape;
    double drill;
};

class DynCopperIndex {
public:
    DynCopperIndex(const Box& area, double bucket) : area_(area), bucket_(bucket) {
        bucket_ = bucket_grid(area, bucket, nx_, ny_);
        cells_.resize(static_cast<std::size_t>(nx_) * static_cast<std::size_t>(ny_));
    }

    int add(const DynItem& item) {
        const int id = static_cast<int>(items_.size());
        items_.push_back(item);
        seen_.push_back(0);
        visit_cells(item.shape.bbox(), [&](std::vector<int>& cell) { cell.push_back(id); });
        return id;
    }

    template <class F>
    void query(const Box& box, F&& fn) {
        if (++stamp_ == 0) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        visit_cells(box, [&](std::vector<int>& cell) {
            for (int id : cell) {
                if (seen_[static_cast<std::size_t>(id)] == stamp_) continue;
                seen_[static_cast<std::size_t>(id)] = stamp_;
                fn(items_[static_cast<std::size_t>(id)]);
            }
        });
    }

private:
    template <class F>
    void visit_cells(const Box& box, F&& fn) {
        const int x0 = cx(box.x0), x1 = cx(box.x1);
        const int y0 = cy(box.y0), y1 = cy(box.y1);
        for (int gy = y0; gy <= y1; ++gy)
            for (int gx = x0; gx <= x1; ++gx)
                fn(cells_[static_cast<std::size_t>(gy) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(gx)]);
    }

    int cx(double x) const { return std::clamp(floor_to_cell((x - area_.x0) / bucket_), 0, nx_ - 1); }
    int cy(double y) const { return std::clamp(floor_to_cell((y - area_.y0) / bucket_), 0, ny_ - 1); }

    Box area_;
    double bucket_;
    int nx_ = 1, ny_ = 1;
    std::vector<DynItem> items_;
    std::vector<std::vector<int>> cells_;
    std::vector<std::uint32_t> seen_;
    std::uint32_t stamp_ = 0;
};

struct NetCopper {
    LayerSpan span;
    Shape shape;
    int pad_k;  // index in b.nets[ni].pads, or -1
};

bool pad_is_on_board(const Board& board, const Pad& pad) {
    if (board.boundaries.empty()) return true;
    if (board.inside_outline(pad.pos)) return true;
    for (const auto& cs : pad.copper) {
        const Box bb = cs.shape.bbox();
        if (board.inside_outline({(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5})) return true;
    }
    return false;
}

std::vector<NetCopper> collect_net_copper(const Board& board, const RouteResult& result, int net_idx,
                                          std::vector<int>& onboard_pad_ks) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, std::max(0, nl - 1)};
    auto span_of = [&](int layer) -> LayerSpan { return layer < 0 ? all_layers : LayerSpan{layer, layer}; };

    std::vector<NetCopper> items;
    onboard_pad_ks.clear();
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    for (std::size_t pk = 0; pk < net.pads.size(); ++pk) {
        const Pad& pad = board.pads[static_cast<std::size_t>(net.pads[pk])];
        if (!pad_is_on_board(board, pad)) continue;
        onboard_pad_ks.push_back(static_cast<int>(pk));
        for (const auto& cs : pad.copper) items.push_back({span_of(cs.layer), cs.shape, static_cast<int>(pk)});
    }
    const NetRoute& nr = result.nets[static_cast<std::size_t>(net_idx)];
    for (const auto& wire : nr.wires) {
        for (std::size_t wi = 0; wi + 1 < wire.pts.size(); ++wi)
            items.push_back({span_of(wire.layer), Shape::capsule(wire.pts[wi], wire.pts[wi + 1], wire.width * 0.5), -1});
    }
    for (const auto& via : nr.vias) {
        if (via.padstack < 0 || static_cast<std::size_t>(via.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(via.padstack)];
        const LayerSpan sp = effective_via_span(board, vp);
        items.push_back({sp.valid(nl) ? sp : all_layers, Shape::circle(via.pos, vp.diameter * 0.5), -1});
    }
    auto add_fixed_wire = [&](const FixedWire& fw) {
        if (fw.net != net_idx) return;
        for (std::size_t wi = 0; wi + 1 < fw.pts.size(); ++wi)
            items.push_back({span_of(fw.layer), Shape::capsule(fw.pts[wi], fw.pts[wi + 1], fw.width * 0.5), -1});
    };
    for (std::size_t fi = 0; fi < board.fixed_wires.size(); ++fi)
        if (fi >= result.fixed_wire_removed.size() || !result.fixed_wire_removed[fi]) add_fixed_wire(board.fixed_wires[fi]);
    for (const auto& part : result.fixed_wire_kept_parts) add_fixed_wire(part.second);
    for (std::size_t fi = 0; fi < board.fixed_vias.size(); ++fi) {
        const FixedVia& fv = board.fixed_vias[fi];
        if (fv.net != net_idx) continue;
        if (fi < result.fixed_via_removed.size() && result.fixed_via_removed[fi]) continue;
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
        const LayerSpan sp = has_override ? resolve_via_span(board, fv) : effective_via_span(board, vp);
        items.push_back({sp.valid(nl) ? sp : all_layers, Shape::circle(fv.pos, vp.diameter * 0.5), -1});
    }
    return items;
}

std::vector<int> compute_copper_roots(const std::vector<NetCopper>& items, std::size_t num_pads) {
    std::vector<int> parent(items.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto find_root = [&](int idx) {
        int cur = idx;
        while (parent[static_cast<std::size_t>(cur)] != cur) cur = parent[static_cast<std::size_t>(cur)];
        while (parent[static_cast<std::size_t>(idx)] != cur) {
            const int nxt = parent[static_cast<std::size_t>(idx)];
            parent[static_cast<std::size_t>(idx)] = cur;
            idx = nxt;
        }
        return cur;
    };
    auto unite = [&](int a_idx, int b_idx) {
        const int ra = find_root(a_idx);
        const int rb = find_root(b_idx);
        if (ra != rb) parent[static_cast<std::size_t>(std::max(ra, rb))] = std::min(ra, rb);
    };

    std::vector<int> first_pad_item(num_pads, -1);
    for (std::size_t idx = 0; idx < items.size(); ++idx) {
        const int pk = items[idx].pad_k;
        if (pk < 0) continue;
        const auto upk = static_cast<std::size_t>(pk);
        if (first_pad_item[upk] < 0) first_pad_item[upk] = static_cast<int>(idx);
        else unite(static_cast<int>(idx), first_pad_item[upk]);
    }
    for (std::size_t ia = 0; ia < items.size(); ++ia) {
        const Box ba = items[ia].shape.bbox().inflated(kNarrowTouchTol);
        for (std::size_t ib = ia + 1; ib < items.size(); ++ib) {
            if (!spans_overlap(items[ia].span, items[ib].span)) continue;
            const Box bb = items[ib].shape.bbox(); if (ba.x1 < bb.x0 || bb.x1 < ba.x0 || ba.y1 < bb.y0 || bb.y1 < ba.y0) continue;
            if (shapes_connect(items[ia].shape, items[ib].shape))
                unite(static_cast<int>(ia), static_cast<int>(ib));
        }
    }
    std::vector<int> roots(items.size());
    for (std::size_t idx = 0; idx < items.size(); ++idx) roots[idx] = find_root(static_cast<int>(idx));
    return roots;
}

std::vector<double> build_axis_coords(std::vector<double> anchors, std::vector<std::pair<double, double>> slots,
                                      double lo, double hi, double pitch) {
    std::vector<double> kept;
    auto try_add = [&](double val, double tol) {
        if (val < lo - 1e-6 || val > hi + 1e-6) return;
        for (double ex : kept)
            if (std::abs(ex - val) <= tol) return;
        kept.push_back(val);
    };
    std::sort(anchors.begin(), anchors.end());
    for (double val : anchors) try_add(val, 0.5);
    std::sort(slots.begin(), slots.end());  // narrowest sub-grid gaps first
    for (const auto& [gap, mid] : slots) {
        (void)gap;
        if (kept.size() >= kNarrowMaxAxisLines) break;
        try_add(mid, 0.5);
    }
    std::sort(kept.begin(), kept.end());
    const double span = std::max(0.0, hi - lo);
    const std::size_t room = kept.size() < kNarrowMaxAxisLines ? (kNarrowMaxAxisLines - kept.size()) : 0;
    if (room >= 2 && span > 0.0) {
        const double step = std::max(pitch, span / static_cast<double>(room));
        for (double cur = quantize_01um(lo); cur <= hi + 1e-6; cur = quantize_01um(cur + step)) {
            auto it = std::lower_bound(kept.begin(), kept.end(), cur);
            bool near = false;
            if (it != kept.end() && std::abs(*it - cur) < 2.0) near = true;
            if (it != kept.begin() && std::abs(*(it - 1) - cur) < 2.0) near = true;
            // The next lower_bound needs an ordered range, including this coordinate.
            if (!near) kept.insert(it, cur);
        }
    }
    return kept;
}

void prune_collinear_pts(std::vector<Vec2>& pts) {
    std::vector<Vec2> out;
    for (const Vec2& pt : pts) {
        while (out.size() >= 2) {
            const Vec2& p0 = out[out.size() - 2];
            const Vec2& p1 = out.back();
            const Vec2 d1 = p1 - p0, d2 = pt - p1;
            const double l1 = norm(d1), l2 = norm(d2);
            if (l1 < 0.05 || l2 < 0.05 || (std::abs(cross(d1, d2)) <= 1e-3 * l1 * l2 && dot(d1, d2) >= 0.0))
                out.pop_back();
            else
                break;
        }
        out.push_back(pt);
    }
    pts = std::move(out);
}

// Item 41: a path that can change layers. The points of a square lattice are the candidates for
// track corners and vias.
struct Lattice {
    Vec2 low;     // the first point, quantized to 0.1 um
    double step;  // quantized to 0.1 um
    int nx, ny, layers;
    // The points in `area` of the lattice that has a point at `through`.
    Lattice(Vec2 through, double pitch, const Box& area, int layer_count) : step(pitch), layers(layer_count) {
        const int left = std::max(0, floor_to_cell((through.x - area.x0) / step));
        const int down = std::max(0, floor_to_cell((through.y - area.y0) / step));
        low = {quantize_01um(through.x - left * step), quantize_01um(through.y - down * step)};
        nx = left + 1 + std::max(0, floor_to_cell((area.x1 - through.x) / step));
        ny = down + 1 + std::max(0, floor_to_cell((area.y1 - through.y) / step));
    }
    int cells() const { return nx * ny; }
    int id(int x, int y, int layer) const { return (layer * ny + y) * nx + x; }
    Vec2 at(int cell) const {
        return {quantize_01um(low.x + (cell % nx) * step), quantize_01um(low.y + (cell / nx) * step)};
    }
};

struct LayeredPath {
    enum class End { Found, Closed, Limit } end = End::Closed;
    int points = 0;     // lattice points that the search expanded
    int via_sites = 0;  // legal via sites among them
    std::vector<std::pair<int, std::vector<Vec2>>> tracks;  // layer and corners
    std::vector<Vec2> vias;
};

// A* from `from` to `to` with integer costs in units of 0.1 um. The checks are exact, so each step
// of the path is legal. With End::Closed, no path on this lattice leaves the points it expanded.
template <class ClearStep, class ClearVia>
LayeredPath find_layered_path(const Lattice& lat, const std::vector<const NetCopper*>& from,
                              const std::vector<const NetCopper*>& to, double via_cost_um, int limit,
                              ClearStep&& clear_step, ClearVia&& clear_via) {
    enum : std::uint8_t { kChecked = 1, kClear = 2, kGoal = 4, kClosed = 8 };
    LayeredPath out;
    const int cells = lat.cells(), nx = lat.nx, ny = lat.ny;
    const std::size_t n = static_cast<std::size_t>(cells) * static_cast<std::size_t>(lat.layers);
    const int straight = static_cast<int>(std::lround(lat.step * 10.0));
    const int diagonal = static_cast<int>(std::lround(lat.step * 10.0 * kNarrowSqrt2));
    const int via_cost = static_cast<int>(std::lround(via_cost_um * 10.0));
    std::vector<std::uint8_t> state(n, 0);
    std::vector<std::int8_t> via_ok(static_cast<std::size_t>(cells), -1);
    auto point_clear = [&](int id) {
        auto& s = state[static_cast<std::size_t>(id)];
        if (!(s & kChecked)) {
            const Vec2 p = lat.at(id % cells);
            s = static_cast<std::uint8_t>(s | kChecked | (clear_step(id / cells, p, p) ? kClear : 0));
        }
        return (s & kClear) != 0;
    };
    auto for_points = [&](const std::vector<const NetCopper*>& copper, auto&& fn) {
        for (const NetCopper* item : copper) {
            const Box bb = item->shape.bbox();
            const int x0 = std::max(0, ceil_to_cell((bb.x0 - lat.low.x) / lat.step));
            const int y0 = std::max(0, ceil_to_cell((bb.y0 - lat.low.y) / lat.step));
            const int x1 = std::min(nx - 1, floor_to_cell((bb.x1 - lat.low.x) / lat.step));
            const int y1 = std::min(ny - 1, floor_to_cell((bb.y1 - lat.low.y) / lat.step));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    if (!point_in_shape(lat.at(y * nx + x), item->shape)) continue;
                    for (int l = std::max(0, item->span.from); l <= std::min(lat.layers - 1, item->span.to); ++l)
                        if (point_clear(lat.id(x, y, l))) fn(lat.id(x, y, l), x, y);
                }
        }
    };
    int gx0 = nx, gy0 = ny, gx1 = -1, gy1 = -1;
    for_points(to, [&](int id, int x, int y) {
        state[static_cast<std::size_t>(id)] |= kGoal;
        gx0 = std::min(gx0, x); gx1 = std::max(gx1, x);
        gy0 = std::min(gy0, y); gy1 = std::max(gy1, y);
    });
    auto bound = [&](int x, int y) {
        if (gx1 < 0) return 0;  // no goal is in reach: the search only measures the closed region
        const int dx = std::max({gx0 - x, x - gx1, 0}), dy = std::max({gy0 - y, y - gy1, 0});
        return std::min(dx, dy) * diagonal + std::abs(dx - dy) * straight;
    };
    using Entry = std::pair<int, int>;  // cost and point; equal costs take the smaller point
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> heap;
    std::vector<int> cost(n, std::numeric_limits<int>::max()), prev(n, -1);
    for_points(from, [&](int id, int x, int y) {
        cost[static_cast<std::size_t>(id)] = 0;
        heap.push({bound(x, y), id});
    });
    int last = -1;
    while (!heap.empty()) {
        const int id = heap.top().second;
        heap.pop();
        const auto u = static_cast<std::size_t>(id);
        if (state[u] & kClosed) continue;
        if (state[u] & kGoal) {
            last = id;
            break;
        }
        if (out.points == limit) {
            out.end = LayeredPath::End::Limit;
            return out;
        }
        state[u] |= kClosed;
        ++out.points;
        const int layer = id / cells, cell = id % cells, x = cell % nx, y = cell / nx;
        const Vec2 p = lat.at(cell);
        auto offer = [&](int next, int c) {
            cost[static_cast<std::size_t>(next)] = c;
            prev[static_cast<std::size_t>(next)] = id;
            heap.push({c + bound(next % cells % nx, next % cells / nx), next});
        };
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if ((dx == 0 && dy == 0) || x + dx < 0 || x + dx >= nx || y + dy < 0 || y + dy >= ny) continue;
                const int next = lat.id(x + dx, y + dy, layer);
                const int c = cost[u] + (dx != 0 && dy != 0 ? diagonal : straight);
                if (c < cost[static_cast<std::size_t>(next)] && point_clear(next) &&
                    clear_step(layer, p, lat.at(next % cells)))
                    offer(next, c);
            }
        auto& via = via_ok[static_cast<std::size_t>(cell)];
        if (via < 0) {
            via = clear_via(p) ? 1 : 0;
            out.via_sites += via;
        }
        if (via == 1)
            for (int l = 0; l < lat.layers; ++l)
                if (const int next = lat.id(x, y, l), c = cost[u] + via_cost; c < cost[static_cast<std::size_t>(next)])
                    offer(next, c);
    }
    if (last < 0) return out;
    out.end = LayeredPath::End::Found;
    std::vector<int> ids;
    for (int id = last; id >= 0; id = prev[static_cast<std::size_t>(id)]) ids.push_back(id);
    std::reverse(ids.begin(), ids.end());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const int layer = ids[i] / cells;
        const Vec2 p = lat.at(ids[i] % cells);
        if (i == 0 || layer != ids[i - 1] / cells) {
            if (i > 0) out.vias.push_back(p);
            out.tracks.push_back({layer, {}});
        }
        out.tracks.back().second.push_back(p);
    }
    return out;
}

}  // namespace

std::vector<double> pour_cover(const Board& board, const KiCadPcb* pcb) {
    Sweep sweep(board.layers.size());
    for (const auto& poly : board.boundaries) sweep.add(poly);
    for (const auto& s : board.cutouts) {
        if (s.kind == Shape::Kind::Polygon) sweep.add(s.pts, true);
        else if (s.r > 0) sweep.add(round_cutout(s), true);
    }
    for (const auto& plane : board.planes) {
        if (plane.layer < 0 || static_cast<std::size_t>(plane.layer) >= board.layers.size()) continue;
        sweep.regions.push_back({plane.layer});
        sweep.add(plane.outline);
        for (const auto& window : plane.windows) sweep.add(window, true);
    }
    if (board.planes.empty() && pcb) add_native(sweep, board, *pcb);
    sweep.measure();
    if (!(sweep.area > 0) || !std::isfinite(sweep.area)) return {};
    for (double& a : sweep.covered) a /= sweep.area;
    return sweep.covered;
}

int recover_narrow_gaps(const Board& board, RouteResult& result, const RouterOptions& opt,
                        const std::function<bool()>& should_stop) {
    auto stop = [&]() { return should_stop && should_stop(); };
    if (stop()) return 0;
    const bool c10 = opt.c10_pad_recovery && opt.cleanup;
    if ((!c10 && opt.poured_inner_layers == 0) || result.nets.empty() || board.nets.empty() || board.layers.empty())
        return 0;

    const std::size_t num_nets = std::min(board.nets.size(), result.nets.size());
    std::vector<int> open_nets;
    for (std::size_t ni = 0; ni < num_nets; ++ni) {
        const NetRoute& nr = result.nets[ni];
        if (nr.fanout || nr.connections <= 0 || nr.connections_routed >= nr.connections) continue;
        open_nets.push_back(static_cast<int>(ni));
    }
    if (open_nets.empty()) return 0;

    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan all_layers{0, nl - 1};
    const PolicyContext pol = PolicyContext::build(board, opt);
    const bool pol_on = pol.active;
    const double rm = routed_margin(board, opt);

    const std::vector<StaticItem> statics = build_static_items(board, opt, true);
    SpatialIndex sidx;
    Box board_area;
    {
        std::vector<Box> boxes;
        boxes.reserve(statics.size());
        for (const auto& si_item : statics) {
            boxes.push_back(si_item.shape.bbox());
            board_area.add(boxes.back());
        }
        sidx.build(boxes, 2000);
    }
    for (const auto& nr : result.nets) {
        for (const auto& w : nr.wires)
            for (const Vec2& pt : w.pts) board_area.add(pt);
        for (const auto& v : nr.vias) board_area.add(v.pos);
    }
    if (board_area.empty()) return 0;

    double max_c = opt.edge_clearance_um;
    for (const auto& si_item : statics) max_c = std::max({max_c, si_item.clearance, si_item.pad_floor});
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni)
        max_c = std::max(max_c, net_clearance(board, static_cast<int>(ni), opt));
    double max_drill = 0.0;
    for (const auto& vp : board.vias) max_drill = std::max(max_drill, vp.drill);
    max_c = std::max(max_c, opt.hole_clearance_um + max_drill * 0.5);
    if (pol_on) max_c = std::max(max_c, std::max(pol.global_max_hard_ka, pol.global_max_dru_clearance) + opt.clearance_margin_um);
    double max_w = board.default_width;
    for (const auto& nr : result.nets)
        for (const auto& w : nr.wires) max_w = std::max(max_w, w.width);
    const double reach = max_c + max_w + max_drill + 2.0;

    DynCopperIndex dyn(board_area.inflated(reach), 2000.0);
    for (std::size_t ni = 0; ni < result.nets.size(); ++ni) {
        const NetRoute& nr = result.nets[ni];
        for (const auto& w : nr.wires) {
            const LayerSpan wsp{w.layer, w.layer};
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
                dyn.add({static_cast<int>(ni), wsp, Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), 0.0});
        }
        for (const auto& v : nr.vias) {
            if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
            const LayerSpan vsp = effective_via_span(board, vp);
            dyn.add({static_cast<int>(ni), vsp.valid(nl) ? vsp : all_layers, Shape::circle(v.pos, vp.diameter * 0.5),
                     vp.drill});
        }
    }

    std::map<int, int>* blockers = nullptr;  // if set, counts the refusals by routed copper of each net
    auto clear_seg = [&](int net_id, int layer, Vec2 pa, Vec2 pb, double width) -> bool {
        if (pol_on) {
            if (!pol.is_layer_allowed(net_id, layer)) return false;
            if (pol.dru_active && !pol.check_dru_segment(net_id, layer, pa, pb, width, opt.clearance_margin_um))
                return false;
        }
        if (!board.boundaries.empty() && (!board.inside_outline(pa) || !board.inside_outline(pb))) return false;
        const Shape seg = Shape::capsule(pa, pb, width * 0.5);
        const double cl = net_clearance(board, net_id, opt);
        const double rcl = routed_clearance(board, net_id, opt);
        const Box qbox = seg.bbox().inflated(reach);
        bool ok = true;
        sidx.query(qbox, [&](int si) {
            if (!ok) return;
            const StaticItem& st = statics[static_cast<std::size_t>(si)];
            if (st.layer >= 0 && st.layer != layer) return;
            double need = cl;
            switch (st.kind) {
                case StaticItem::Kind::ViaKeepout:
                    return;
                case StaticItem::Kind::Edge:
                    need = opt.edge_clearance_um;
                    break;
                case StaticItem::Kind::Keepout:
                case StaticItem::Kind::WireKeepout:
                    if (st.rule_area) need = st.clearance;
                    break;
                case StaticItem::Kind::MaskKeepout:
                    if (st.net == net_id && net_id >= 0) return;
                    need = st.clearance;
                    break;
                case StaticItem::Kind::Pad:
                case StaticItem::Kind::FixedCopper:
                    if (st.net == net_id && net_id >= 0) return;
                    need = std::max(cl, st.clearance);
                    if (pol_on) {
                        const DruItemType tb = static_item_dru_type(st.kind, st.multilayer, st.is_fixed_via, st.drill,
                                                                    st.pad_hole);
                        need = pol.effective_pair_clearance(net_id, st.net, layer, pa, pb, need,
                                                            opt.clearance_margin_um, DruItemType::Track, tb);
                    }
                    if (st.drill > 0.0) {
                        double hole_need = std::max(opt.hole_clearance_um, st.pad_floor);
                        if (pol_on && pol.dru_active)
                            hole_need = pol.dru_hole_clearance(net_id, layer, st.shape.a, hole_need, opt.clearance_margin_um);
                        if (dist_point_shape(st.shape.a, seg) < st.drill * 0.5 + hole_need + kNarrowSafetyEps) ok = false;
                    }
                    break;
            }
            const double dist = dist_shape_shape(seg, st.shape);
            if (dist < need + kNarrowSafetyEps || dist <= kZeroGap) ok = false;
        });
        if (!ok) return false;
        const LayerSpan lsp{layer, layer};
        dyn.query(qbox, [&](const DynItem& other) {
            if (!ok || other.net == net_id) return;
            if (!spans_overlap(lsp, other.span)) return;
            double need = std::max(rcl, routed_clearance(board, other.net, opt));
            if (pol_on) {
                const DruItemType tb = (other.drill > 0.0 || other.shape.kind == Shape::Kind::Circle)
                                           ? DruItemType::Via
                                           : DruItemType::Track;
                need = pol.effective_pair_clearance(net_id, other.net, layer, pa, pb, need, rm, DruItemType::Track, tb);
            }
            const double dist = dist_shape_shape(seg, other.shape);
            if (dist < need + kNarrowSafetyEps || dist <= kZeroGap) ok = false;
            if (other.drill > 0.0) {
                double hole_need = opt.hole_clearance_um;
                if (pol_on && pol.dru_active)
                    hole_need = pol.dru_hole_clearance(net_id, layer, other.shape.a, hole_need, opt.clearance_margin_um);
                if (dist_point_shape(other.shape.a, seg) < other.drill * 0.5 + hole_need + kNarrowSafetyEps) ok = false;
            }
            if (!ok && blockers) ++(*blockers)[other.net];
        });
        return ok;
    };

    // Replace runs of points by fewer octilinear segments if each new segment is clear.
    auto shorten = [&](int net_id, int layer, double width, std::vector<Vec2>& raw_pts) {
        for (int pass = 0; pass < 3; ++pass) {
            bool shortened = false;
            std::vector<Vec2> out;
            out.push_back(raw_pts.front());
            std::size_t idx = 0;
            while (idx + 1 < raw_pts.size()) {
                std::size_t best_j = idx + 1;
                std::vector<Vec2> best_rep{raw_pts[idx + 1]};
                for (std::size_t j = raw_pts.size() - 1; j > idx + 1; --j) {
                    const Vec2 pa = raw_pts[idx];
                    const Vec2 pb = raw_pts[j];
                    if (octilinear_seg(pa, pb)) {
                        if (clear_seg(net_id, layer, pa, pb, width)) {
                            best_j = j;
                            best_rep = {pb};
                            shortened = true;
                            break;
                        }
                    } else {
                        const double diag = std::min(std::abs(pb.x - pa.x), std::abs(pb.y - pa.y));
                        const double sx = pb.x > pa.x ? 1.0 : -1.0;
                        const double sy = pb.y > pa.y ? 1.0 : -1.0;
                        const Vec2 m1{quantize_01um(pa.x + sx * diag), quantize_01um(pa.y + sy * diag)};
                        const Vec2 m2{quantize_01um(pb.x - sx * diag), quantize_01um(pb.y - sy * diag)};
                        if (clear_seg(net_id, layer, pa, m1, width) &&
                            clear_seg(net_id, layer, m1, pb, width)) {
                            best_j = j;
                            best_rep = {m1, pb};
                            shortened = true;
                            break;
                        }
                        if (clear_seg(net_id, layer, pa, m2, width) &&
                            clear_seg(net_id, layer, m2, pb, width)) {
                            best_j = j;
                            best_rep = {m2, pb};
                            shortened = true;
                            break;
                        }
                    }
                }
                for (const Vec2& rp : best_rep)
                    if (norm(rp - out.back()) > 0.05) out.push_back(rp);
                idx = best_j;
            }
            prune_collinear_pts(out);
            raw_pts = std::move(out);
            if (!shortened) break;
        }
    };

    // Item 41: the via rules of verify_routes_raw(), and no via on a pad of the net itself.
    std::unique_ptr<StaticChecker> via_statics;
    if (c10) via_statics = std::make_unique<StaticChecker>(board, opt, pol_on ? &pol : nullptr);
    auto clear_via = [&](int net_id, const ViaPadstack& vp, Vec2 at) {
        const Shape disc = Shape::circle(at, vp.diameter * 0.5);
        if (!via_statics->clear(net_id, -1, true, disc, vp.drill)) return false;
        for (int pi : board.nets[static_cast<std::size_t>(net_id)].pads)
            for (const auto& cs : board.pads[static_cast<std::size_t>(pi)].copper)
                if (dist_shape_shape(disc, cs.shape) <= kNarrowTouchTol) return false;
        auto holes_apart = [&](Vec2 other, double drill, double radius, bool same_net) {
            const double gap = opt.hole_gap(same_net);
            const HoleSpacingScope scope{{at, disc.r}, {other, radius}};
            const double need = pol_on ? scope.minimum(pol, same_net, gap, rm) : gap;
            return norm(at - other) >= (vp.drill + drill) * 0.5 + need + kNarrowSafetyEps;
        };
        for (const auto& own : result.nets[static_cast<std::size_t>(net_id)].vias) {
            const ViaPadstack& op = board.vias[static_cast<std::size_t>(own.padstack)];
            if (!holes_apart(own.pos, op.drill, op.diameter / 2, true) || norm(at - own.pos) < (vp.diameter + op.diameter) * 0.5) return false;
        }
        const double rcl = routed_clearance(board, net_id, opt);
        bool ok = true;
        dyn.query(disc.bbox().inflated(reach + std::max(opt.hole_gap(false), pol.custom_hole_bound)), [&](const DynItem& other) {
            if (!ok || other.net == net_id) return;
            double need = std::max(rcl, routed_clearance(board, other.net, opt));
            double hole = opt.hole_clearance_um, other_hole = hole;
            if (pol_on) {
                const DruItemType tb = (other.drill > 0.0 || other.shape.kind == Shape::Kind::Circle)
                                           ? DruItemType::Via
                                           : DruItemType::Track;
                need = pol.effective_pair_clearance_span(net_id, other.net, other.span.from, other.span.to, disc,
                                                         other.shape, need, rm, DruItemType::Via, tb);
                hole = pol.dru_hole_clearance(net_id, other.span.from, at, hole, rm);
                other_hole = pol.dru_hole_clearance(other.net, 0, other.shape.a, other_hole, rm);
            }
            if (dist_shape_shape(disc, other.shape) < need + kNarrowSafetyEps ||
                dist_point_shape(at, other.shape) < vp.drill * 0.5 + hole + kNarrowSafetyEps ||
                (other.drill > 0.0 && (!holes_apart(other.shape.a, other.drill, other.shape.r, false) ||
                                       dist_point_shape(other.shape.a, disc) < other.drill * 0.5 + other_hole + kNarrowSafetyEps))) {
                ok = false;
                if (blockers) ++(*blockers)[other.net];
            }
        });
        return ok;
    };

    const double base_pitch = std::clamp(result.grid_um > 0.0 ? result.grid_um : 100.0, 80.0, 150.0);
    // An irregular X/Y grid can miss a straight channel between two rows of rotated pads.
    // Offset both ends by the same amount. Each short lead is normal to the diagonal.
    auto diagonal_bridge = [&](int net, int layer, double width, const std::vector<Vec2>& from,
                               const std::vector<Vec2>& to) -> std::vector<Vec2> {
        int pairs_left = 64;
        for (Vec2 a : from) {
            for (Vec2 b : to) {
                const Vec2 d = b - a;
                if (std::abs(d.x) < 0.1 || std::abs(std::abs(d.x) - std::abs(d.y)) > 0.05 ||
                    norm(d) > kC10MaxDistanceUm) continue;
                if (pairs_left-- == 0) return {};
                if (clear_seg(net, layer, a, b, width)) return {a, b};
                for (int step = 1; step <= 32; ++step) {
                    const double offset = quantize_01um(step * base_pitch / 4);
                    for (double dx : {-offset, offset}) {
                        const Vec2 shift{dx, d.x * d.y > 0 ? -dx : dx};
                        const Vec2 u = a + shift, v = b + shift;
                        if (clear_seg(net, layer, a, u, width) && clear_seg(net, layer, v, b, width) &&
                            clear_seg(net, layer, u, v, width)) return {a, u, v, b};
                    }
                }
            }
        }
        return {};
    };
    // Item 41: leave a pad group on a short exact track, change layers at a legal via and continue
    // to another group. All copper stays in place. A short search from each group comes first: if
    // one group is closed, the net cannot be complete. The issues then give the cause.
    auto via_access = [&](int net_id, const std::vector<NetCopper>& copper, const std::vector<int>& roots,
                          const std::vector<int>& groups, const std::vector<std::vector<int>>& group_pads,
                          int& points_left) {
        const Net& bn = board.nets[static_cast<std::size_t>(net_id)];
        NetRoute& nr = result.nets[static_cast<std::size_t>(net_id)];
        if (bn.via < 0) return false;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(bn.via)];
        if (!effective_via_span(board, vp).is_full_through(nl)) return false;
        const Box outline = board.outline_bbox();
        const Box& area = outline.empty() ? board_area : outline;
        if ((area.x1 - area.x0) * (area.y1 - area.y0) * nl > kC10MaxLattice * base_pitch * base_pitch) {
            nr.issues.push_back("pad access: the board is too large for the search");
            return false;
        }
        const double base_w = bn.width > 0.0 ? bn.width : board.default_width;
        std::vector<double> widths(static_cast<std::size_t>(nl), base_w);
        if (pol_on)
            for (int l = 0; l < nl; ++l) widths[static_cast<std::size_t>(l)] = pol.layer_width(net_id, l, base_w);
        const double via_cost = 2.0 * (vp.diameter + routed_clearance(board, net_id, opt));
        auto first_pad = [&](std::size_t group) -> const Pad& {
            return board.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(group_pads[group].front())])];
        };
        auto search = [&](std::size_t group, int limit) {
            const Vec2 pos = first_pad(group).pos;
            const Lattice lat({quantize_01um(pos.x), quantize_01um(pos.y)}, quantize_01um(base_pitch), area, nl);
            std::vector<const NetCopper*> from, to;
            for (std::size_t i = 0; i < copper.size(); ++i) {
                if (roots[i] == groups[group]) from.push_back(&copper[i]);
                else if (std::find(groups.begin(), groups.end(), roots[i]) != groups.end()) to.push_back(&copper[i]);
            }
            std::map<int, int> refusals;
            blockers = &refusals;
            LayeredPath path = find_layered_path(
                lat, from, to, via_cost, std::min(limit, points_left),
                [&](int l, Vec2 a, Vec2 b) { return clear_seg(net_id, l, a, b, widths[static_cast<std::size_t>(l)]); },
                [&](Vec2 p) { return clear_via(net_id, vp, p); });
            blockers = nullptr;
            points_left -= path.points;
            if (path.end == LayeredPath::End::Closed) {
                std::vector<std::pair<int, int>> worst;  // most refusals first, then the net index
                for (const auto& [net, count] : refusals) worst.push_back({-count, net});
                std::sort(worst.begin(), worst.end());
                std::string why = "pad access: " + first_pad(group).ref + "-" + first_pad(group).pin + " is closed after " +
                                  std::to_string(path.points) + " points and " + std::to_string(path.via_sites) + " via sites";
                for (std::size_t i = 0; i < std::min<std::size_t>(worst.size(), 6); ++i)
                    why += (i ? ", " : "; routed copper in the way: ") + board.nets[static_cast<std::size_t>(worst[i].second)].name;
                nr.issues.push_back(worst.empty() ? why + "; no routed copper in the way" : why);
            }
            return path;
        };
        std::vector<std::size_t> order(groups.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return group_pads[a].size() < group_pads[b].size();
        });
        LayeredPath path;
        path.end = LayeredPath::End::Limit;
        bool closed = false;
        for (std::size_t group : order) {
            LayeredPath probe = search(group, kC10ProbePoints);
            closed = closed || probe.end == LayeredPath::End::Closed;
            if (probe.end == LayeredPath::End::Found && path.end != LayeredPath::End::Found) path = std::move(probe);
        }
        if (closed) return false;
        for (std::size_t group : {order.front(), order.back()})
            if (path.end == LayeredPath::End::Limit) path = search(group, kC10MaxPoints);
        if (path.end == LayeredPath::End::Limit)
            nr.issues.push_back("pad access: no path in the search limit");
        if (path.end != LayeredPath::End::Found) return false;
        for (auto& [layer, pts] : path.tracks) {
            const double width = widths[static_cast<std::size_t>(layer)];
            prune_collinear_pts(pts);
            if (pts.size() < 2) continue;
            shorten(net_id, layer, width, pts);
            nr.wires.push_back({layer, width, std::move(pts)});
        }
        for (Vec2 p : path.vias) nr.vias.push_back({bn.via, p});
        ++nr.connections_routed;
        return true;
    };
    int total_recovered = 0;

    for (int net_id : open_nets) {
        if (stop()) break;
        if (pol_on && pol.is_kelvin_net(net_id)) continue;
        const std::size_t uni = static_cast<std::size_t>(net_id);
        const Net& bn = board.nets[uni];
        NetRoute& nr = result.nets[uni];

        // The trial can only append wires. Do not publish them to the obstacle index
        // until the entire net passes. Other nets and all previous pad pairs stay intact.
        const auto first_wire = nr.wires.size();
        const auto first_via = nr.vias.size();
        int points_left = kC10NetPoints;
        const int before = nr.connections_routed;
        while (nr.connections_routed < nr.connections) {
            std::vector<int> onboard_pad_ks;
            const std::vector<NetCopper> copper = collect_net_copper(board, result, net_id, onboard_pad_ks);
            if (onboard_pad_ks.size() < 2) break;
            const std::vector<int> roots = compute_copper_roots(copper, bn.pads.size());

            std::vector<int> comp_ids;
            std::vector<std::vector<int>> comp_pads;
            for (int pk : onboard_pad_ks) {
                int item_idx = -1;
                for (std::size_t ci = 0; ci < copper.size(); ++ci) {
                    if (copper[ci].pad_k == pk) {
                        item_idx = static_cast<int>(ci);
                        break;
                    }
                }
                if (item_idx < 0) continue;
                const int root = roots[static_cast<std::size_t>(item_idx)];
                auto it = std::find(comp_ids.begin(), comp_ids.end(), root);
                if (it == comp_ids.end()) {
                    comp_ids.push_back(root);
                    comp_pads.push_back({pk});
                } else {
                    comp_pads[static_cast<std::size_t>(it - comp_ids.begin())].push_back(pk);
                }
            }
            if (comp_ids.size() < 2) break;

            std::size_t best_comp = 0;
            for (std::size_t ci = 1; ci < comp_ids.size(); ++ci) {
                if (comp_pads[ci].size() < comp_pads[best_comp].size() ||
                    (comp_pads[ci].size() == comp_pads[best_comp].size() && comp_pads[ci][0] < comp_pads[best_comp][0]))
                    best_comp = ci;
            }
            const int root_a = comp_ids[best_comp];

            std::vector<int> cand_layers;
            for (int layer = 0; layer < nl; ++layer) {
                if (pol_on && !pol.is_layer_allowed(net_id, layer)) continue;
                bool has_a = false, has_t = false;
                for (std::size_t ci = 0; ci < copper.size(); ++ci) {
                    if (!spans_overlap(copper[ci].span, LayerSpan{layer, layer})) continue;
                    if (roots[ci] == root_a) has_a = true;
                    else has_t = true;
                }
                if (has_a && has_t) cand_layers.push_back(layer);
            }
            std::sort(cand_layers.begin(), cand_layers.end(), [&](int la, int lb) {
                const double ca = pol.layer_cost_active ? pol.layer_cost_scale[static_cast<std::size_t>(la)] : 1.0;
                const double cb = pol.layer_cost_active ? pol.layer_cost_scale[static_cast<std::size_t>(lb)] : 1.0;
                if (ca != cb) return ca < cb;
                return la < lb;
            });

            bool joined_one = false;
            for (int layer : cand_layers) {
                if (joined_one) break;
                const double base_w = bn.width > 0.0 ? bn.width : board.default_width;
                const double width = pol_on ? pol.layer_width(net_id, layer, base_w) : base_w;
                const double hw = width * 0.5;
                const double cl = net_clearance(board, net_id, opt);
                const double rcl = routed_clearance(board, net_id, opt);

                std::vector<const Shape*> shapes_a, shapes_t;
                std::vector<Vec2> anchors_a, anchors_t;
                auto add_item_anchors = [&](const NetCopper& item, std::vector<Vec2>& out_pts) {
                    if (item.pad_k >= 0) {
                        const Pad& pad = board.pads[static_cast<std::size_t>(bn.pads[static_cast<std::size_t>(item.pad_k)])];
                        const Box bb = item.shape.bbox();
                        Vec2 pt = point_in_shape(pad.pos, item.shape)
                                      ? pad.pos
                                      : Vec2{(bb.x0 + bb.x1) * 0.5, (bb.y0 + bb.y1) * 0.5};
                        const Vec2 qpt{quantize_01um(pt.x), quantize_01um(pt.y)};
                        if (point_in_shape(qpt, item.shape)) pt = qpt;
                        out_pts.push_back(pt);
                    } else if (item.shape.kind == Shape::Kind::Capsule) {
                        out_pts.push_back({quantize_01um(item.shape.a.x), quantize_01um(item.shape.a.y)});
                        out_pts.push_back({quantize_01um(item.shape.b.x), quantize_01um(item.shape.b.y)});
                    } else if (item.shape.kind == Shape::Kind::Circle) {
                        out_pts.push_back({quantize_01um(item.shape.a.x), quantize_01um(item.shape.a.y)});
                    }
                };
                for (std::size_t ci = 0; ci < copper.size(); ++ci) {
                    if (!spans_overlap(copper[ci].span, LayerSpan{layer, layer})) continue;
                    // A loose stub cannot close a pad connection.
                    if (c10 && std::find(comp_ids.begin(), comp_ids.end(), roots[ci]) == comp_ids.end()) continue;
                    if (roots[ci] == root_a) {
                        shapes_a.push_back(&copper[ci].shape);
                        add_item_anchors(copper[ci], anchors_a);
                    } else {
                        shapes_t.push_back(&copper[ci].shape);
                        add_item_anchors(copper[ci], anchors_t);
                    }
                }
                if (anchors_a.empty() || anchors_t.empty()) continue;
                if (c10) {
                    auto path = diagonal_bridge(net_id, layer, width, anchors_a, anchors_t);
                    if (!path.empty()) {
                        nr.wires.push_back({layer, width, std::move(path)});
                        ++nr.connections_routed;
                        joined_one = true;
                        break;
                    }
                }

                double best_d2 = std::numeric_limits<double>::infinity();
                Vec2 best_pa = anchors_a.front(), best_pt = anchors_t.front();
                for (const Vec2& pa : anchors_a) {
                    for (const Vec2& pt : anchors_t) {
                        const double dx = pa.x - pt.x, dy = pa.y - pt.y;
                        const double d2 = dx * dx + dy * dy;
                        if (d2 < best_d2) {
                            best_d2 = d2;
                            best_pa = pa;
                            best_pt = pt;
                        }
                    }
                }

                if (c10 && best_d2 > kC10MaxDistanceUm * kC10MaxDistanceUm) continue;
                for (double win_margin : {3000.0, 6000.0}) {
                    if (joined_one) break;
                    Box win;
                    win.add(best_pa);
                    win.add(best_pt);
                    win = win.inflated(win_margin);
                    if (!board.boundaries.empty()) {
                        Box bb_board;
                        for (const auto& poly : board.boundaries)
                            for (const Vec2& bp : poly) bb_board.add(bp);
                        win.x0 = std::max(win.x0, bb_board.x0 - 100.0);
                        win.y0 = std::max(win.y0, bb_board.y0 - 100.0);
                        win.x1 = std::min(win.x1, bb_board.x1 + 100.0);
                        win.y1 = std::min(win.y1, bb_board.y1 + 100.0);
                    }

                    std::vector<Box> obs_boxes;
                    const double slot_reach = std::max({cl, rcl, opt.edge_clearance_um}) + max_w + 2.0;
                    const Box qwin = win.inflated(slot_reach);
                    sidx.query(qwin, [&](int si) {
                        const StaticItem& st = statics[static_cast<std::size_t>(si)];
                        if (st.layer >= 0 && st.layer != layer) return;
                        if (st.kind == StaticItem::Kind::ViaKeepout) return;
                        if ((st.kind == StaticItem::Kind::Pad || st.kind == StaticItem::Kind::FixedCopper ||
                             st.kind == StaticItem::Kind::MaskKeepout) &&
                            st.net == net_id && net_id >= 0)
                            return;
                        double need = st.kind == StaticItem::Kind::Edge
                                          ? opt.edge_clearance_um
                                          : (st.kind == StaticItem::Kind::MaskKeepout ? st.clearance
                                                                                      : std::max(cl, st.clearance));
                        if (pol_on && (st.kind == StaticItem::Kind::Pad || st.kind == StaticItem::Kind::FixedCopper)) {
                            const DruItemType tb = static_item_dru_type(st.kind, st.multilayer, st.is_fixed_via,
                                                                        st.drill, st.pad_hole);
                            need = pol.effective_pair_clearance(net_id, st.net, layer, st.shape.a, st.shape.b, need,
                                                                opt.clearance_margin_um, DruItemType::Track, tb);
                        }
                        obs_boxes.push_back(st.shape.bbox().inflated(hw + need));
                    });
                    const LayerSpan lsp{layer, layer};
                    dyn.query(qwin, [&](const DynItem& other) {
                        if (other.net == net_id || !spans_overlap(lsp, other.span)) return;
                        double need = std::max(rcl, routed_clearance(board, other.net, opt));
                        if (pol_on) {
                            const DruItemType tb = (other.drill > 0.0 || other.shape.kind == Shape::Kind::Circle)
                                                       ? DruItemType::Via
                                                       : DruItemType::Track;
                            need = pol.effective_pair_clearance(net_id, other.net, layer, other.shape.a, other.shape.b,
                                                                need, rm, DruItemType::Track, tb);
                        }
                        obs_boxes.push_back(other.shape.bbox().inflated(hw + need));
                    });

                    // Bound the pairwise gap scan on dense boards.
                    if (c10 && obs_boxes.size() > kC10MaxObstacles) continue;
                    std::vector<double> anchor_x, anchor_y;
                    for (const Vec2& pa : anchors_a) {
                        if (win.contains(pa)) {
                            anchor_x.push_back(pa.x);
                            anchor_y.push_back(pa.y);
                        }
                    }
                    for (const Vec2& pt : anchors_t) {
                        if (win.contains(pt)) {
                            anchor_x.push_back(pt.x);
                            anchor_y.push_back(pt.y);
                        }
                    }
                    if (c10) {
                        // Add two local phases beside each terminal. Keep the board grid fixed.
                        for (Vec2 pt : {best_pa, best_pt}) {
                            for (double shift : {-base_pitch / 4, base_pitch / 4}) {
                                anchor_x.push_back(quantize_01um(pt.x + shift));
                                anchor_y.push_back(quantize_01um(pt.y + shift));
                            }
                        }
                        if (anchor_x.size() > kNarrowMaxAxisLines) continue;
                    }
                    std::vector<std::pair<double, double>> slot_x, slot_y;
                    const double slot_cap = 3.0 * base_pitch;
                    for (std::size_t oi = 0; oi < obs_boxes.size(); ++oi) {
                        const Box& ba = obs_boxes[oi];
                        for (std::size_t oj = oi + 1; oj < obs_boxes.size(); ++oj) {
                            const Box& bb = obs_boxes[oj];
                            if (std::min(ba.y1, bb.y1) >= std::max(ba.y0, bb.y0)) {
                                if (ba.x1 < bb.x0 && bb.x0 - ba.x1 > 0.1 && bb.x0 - ba.x1 <= slot_cap)
                                    slot_x.emplace_back(bb.x0 - ba.x1, quantize_01um((ba.x1 + bb.x0) * 0.5));
                                else if (bb.x1 < ba.x0 && ba.x0 - bb.x1 > 0.1 && ba.x0 - bb.x1 <= slot_cap)
                                    slot_x.emplace_back(ba.x0 - bb.x1, quantize_01um((bb.x1 + ba.x0) * 0.5));
                            }
                            if (std::min(ba.x1, bb.x1) >= std::max(ba.x0, bb.x0)) {
                                if (ba.y1 < bb.y0 && bb.y0 - ba.y1 > 0.1 && bb.y0 - ba.y1 <= slot_cap)
                                    slot_y.emplace_back(bb.y0 - ba.y1, quantize_01um((ba.y1 + bb.y0) * 0.5));
                                else if (bb.y1 < ba.y0 && ba.y0 - bb.y1 > 0.1 && ba.y0 - bb.y1 <= slot_cap)
                                    slot_y.emplace_back(ba.y0 - bb.y1, quantize_01um((bb.y1 + ba.y0) * 0.5));
                            }
                        }
                    }

                    const std::vector<double> xs =
                        build_axis_coords(std::move(anchor_x), std::move(slot_x), win.x0, win.x1, base_pitch);
                    const std::vector<double> ys =
                        build_axis_coords(std::move(anchor_y), std::move(slot_y), win.y0, win.y1, base_pitch);
                    if (xs.empty() || ys.empty()) continue;

                    const int nx = static_cast<int>(xs.size());
                    const int ny = static_cast<int>(ys.size());
                    const std::size_t n_nodes = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
                    auto node_id = [nx](int gx, int gy) { return gy * nx + gx; };
                    auto node_pt = [&](int id) -> Vec2 {
                        return {xs[static_cast<std::size_t>(id % nx)], ys[static_cast<std::size_t>(id / nx)]};
                    };

                    std::vector<std::int8_t> pt_ok(n_nodes, -1);
                    auto vertex_clear = [&](int id) -> bool {
                        std::int8_t& slot = pt_ok[static_cast<std::size_t>(id)];
                        if (slot < 0) {
                            const Vec2 vp = node_pt(id);
                            slot = clear_seg(net_id, layer, vp, vp, width) ? 1 : 0;
                        }
                        return slot == 1;
                    };

                    std::vector<int> starts;
                    std::vector<std::uint8_t> is_goal(n_nodes, 0);
                    Box goal_box;
                    for (int gy = 0; gy < ny; ++gy) {
                        for (int gx = 0; gx < nx; ++gx) {
                            const Vec2 pt{xs[static_cast<std::size_t>(gx)], ys[static_cast<std::size_t>(gy)]};
                            const int id = node_id(gx, gy);
                            for (const Shape* sh : shapes_a) {
                                if (point_in_shape(pt, *sh) && vertex_clear(id)) {
                                    starts.push_back(id);
                                    break;
                                }
                            }
                            for (const Shape* sh : shapes_t) {
                                if (point_in_shape(pt, *sh) && vertex_clear(id)) {
                                    is_goal[static_cast<std::size_t>(id)] = 1;
                                    goal_box.add(pt);
                                    break;
                                }
                            }
                        }
                    }
                    if (starts.empty() || goal_box.empty()) continue;

                    auto heuristic = [&](Vec2 pt) -> double {
                        const double cx = std::clamp(pt.x, goal_box.x0, goal_box.x1);
                        const double cy = std::clamp(pt.y, goal_box.y0, goal_box.y1);
                        return octilinear_dist(pt, {cx, cy});
                    };

                    struct HeapEntry {
                        double f;
                        int id;
                        bool operator>(const HeapEntry& rhs) const {
                            if (f != rhs.f) return f > rhs.f;
                            return id > rhs.id;
                        }
                    };
                    std::priority_queue<HeapEntry, std::vector<HeapEntry>, std::greater<HeapEntry>> open_heap;
                    std::vector<double> g_cost(n_nodes, std::numeric_limits<double>::infinity());
                    std::vector<int> prev_node(n_nodes, -1);
                    std::vector<std::uint8_t> prev_bend(n_nodes, 0);
                    std::vector<std::uint8_t> closed(n_nodes, 0);

                    for (int sid : starts) {
                        g_cost[static_cast<std::size_t>(sid)] = 0.0;
                        open_heap.push({heuristic(node_pt(sid)), sid});
                    }

                    static constexpr std::array<std::pair<int, int>, 8> kSteps = {
                        {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};

                    int found_goal = -1;
                    int expansions = 0;
                    while (!open_heap.empty() && expansions < kNarrowMaxExpansions) {
                        const HeapEntry cur = open_heap.top();
                        open_heap.pop();
                        const std::size_t u = static_cast<std::size_t>(cur.id);
                        if (closed[u]) continue;
                        closed[u] = 1;
                        if (is_goal[u]) {
                            found_goal = cur.id;
                            break;
                        }
                        ++expansions;
                        const int ux = cur.id % nx;
                        const int uy = cur.id / nx;
                        const Vec2 pu = node_pt(cur.id);
                        const double gu = g_cost[u];

                        for (const auto& [sdx, sdy] : kSteps) {
                            const int vx = ux + sdx;
                            const int vy = uy + sdy;
                            if (vx < 0 || vx >= nx || vy < 0 || vy >= ny) continue;
                            const int vid = node_id(vx, vy);
                            const std::size_t v = static_cast<std::size_t>(vid);
                            if (closed[v] || !vertex_clear(vid)) continue;
                            const Vec2 pv = node_pt(vid);
                            const double cand_g = gu + octilinear_dist(pu, pv);
                            if (cand_g + 1e-9 >= g_cost[v]) continue;

                            std::uint8_t bend = 0;
                            bool step_ok = false;
                            if (sdx == 0 || sdy == 0) {
                                step_ok = clear_seg(net_id, layer, pu, pv, width);
                            } else {
                                const double adx = std::abs(pv.x - pu.x);
                                const double ady = std::abs(pv.y - pu.y);
                                const double diag = std::min(adx, ady);
                                if (std::abs(adx - ady) < 0.05) {
                                    step_ok = clear_seg(net_id, layer, pu, pv, width);
                                } else {
                                    const double sx = pv.x > pu.x ? 1.0 : -1.0;
                                    const double sy = pv.y > pu.y ? 1.0 : -1.0;
                                    const Vec2 m1{quantize_01um(pu.x + sx * diag), quantize_01um(pu.y + sy * diag)};
                                    if (clear_seg(net_id, layer, pu, m1, width) &&
                                        clear_seg(net_id, layer, m1, pv, width)) {
                                        step_ok = true;
                                        bend = 1;
                                    } else {
                                        const Vec2 m2{quantize_01um(pv.x - sx * diag), quantize_01um(pv.y - sy * diag)};
                                        if (clear_seg(net_id, layer, pu, m2, width) &&
                                            clear_seg(net_id, layer, m2, pv, width)) {
                                            step_ok = true;
                                            bend = 2;
                                        }
                                    }
                                }
                            }
                            if (!step_ok) continue;
                            g_cost[v] = cand_g;
                            prev_node[v] = cur.id;
                            prev_bend[v] = bend;
                            open_heap.push({cand_g + heuristic(pv), vid});
                        }
                    }

                    if (found_goal < 0) continue;

                    std::vector<int> rev_nodes;
                    for (int cur = found_goal; cur >= 0; cur = prev_node[static_cast<std::size_t>(cur)])
                        rev_nodes.push_back(cur);
                    std::reverse(rev_nodes.begin(), rev_nodes.end());

                    std::vector<Vec2> raw_pts;
                    raw_pts.push_back(node_pt(rev_nodes.front()));
                    for (std::size_t ri = 1; ri < rev_nodes.size(); ++ri) {
                        const Vec2 pa = node_pt(rev_nodes[ri - 1]);
                        const Vec2 pb = node_pt(rev_nodes[ri]);
                        const std::uint8_t bend = prev_bend[static_cast<std::size_t>(rev_nodes[ri])];
                        if (bend != 0) {
                            const double diag = std::min(std::abs(pb.x - pa.x), std::abs(pb.y - pa.y));
                            const double sx = pb.x > pa.x ? 1.0 : -1.0;
                            const double sy = pb.y > pa.y ? 1.0 : -1.0;
                            const Vec2 mid = (bend == 1)
                                                 ? Vec2{quantize_01um(pa.x + sx * diag), quantize_01um(pa.y + sy * diag)}
                                                 : Vec2{quantize_01um(pb.x - sx * diag), quantize_01um(pb.y - sy * diag)};
                            if (norm(mid - raw_pts.back()) > 0.05) raw_pts.push_back(mid);
                        }
                        if (norm(pb - raw_pts.back()) > 0.05) raw_pts.push_back(pb);
                    }
                    prune_collinear_pts(raw_pts);

                    shorten(net_id, layer, width, raw_pts);

                    bool final_ok = raw_pts.size() >= 2;
                    for (std::size_t k = 0; final_ok && k + 1 < raw_pts.size(); ++k)
                        if (!clear_seg(net_id, layer, raw_pts[k], raw_pts[k + 1], width)) final_ok = false;
                    if (!final_ok) continue;

                    nr.wires.push_back({layer, width, raw_pts});
                    ++nr.connections_routed;
                    joined_one = true;
                }
            }
            if (!joined_one && c10) joined_one = via_access(net_id, copper, roots, comp_ids, comp_pads, points_left);
            if (!joined_one) break;
        }
        if (nr.connections_routed == before) continue;
        if (c10) {
            bool trial_ok = nr.complete() && check_copper_connected(board, result, net_id);
            if (trial_ok) {
                const auto viols = verify_routes_raw(board, result, opt);
                for (const auto& v : viols) {
                    if (v.net_a == net_id || v.net_b == net_id) {
                        trial_ok = false;
                        break;
                    }
                }
            }
            if (!trial_ok) {
                nr.wires.resize(first_wire);
                nr.vias.resize(first_via);
                if (nr.complete()) nr.issues.push_back("pad access: the exact check refused the trial");
                nr.connections_routed = before;
                continue;
            }
        }
        for (std::size_t wi = first_wire; wi < nr.wires.size(); ++wi) {
            const auto& wire = nr.wires[wi];
            for (std::size_t k = 1; k < wire.pts.size(); ++k)
                dyn.add({net_id, {wire.layer, wire.layer},
                         Shape::capsule(wire.pts[k - 1], wire.pts[k], wire.width * 0.5), 0.0});
        }
        for (std::size_t vi = first_via; vi < nr.vias.size(); ++vi) {
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(nr.vias[vi].padstack)];
            dyn.add({net_id, all_layers, Shape::circle(nr.vias[vi].pos, vp.diameter * 0.5), vp.drill});
        }
        total_recovered += nr.connections_routed - before;
        if (nr.complete()) nr.issues.clear();
    }
    return total_recovered;
}

double pour_via_pierce_cost(const Board& board, int net_idx, Vec2 pos_dsn_um,
                            int layer_a, int layer_b, double cost_per_layer) {
    return kr::foreign_pour_via_pierce_cost(board, net_idx, pos_dsn_um, layer_a, layer_b, cost_per_layer);
}
}  // namespace kr::detail
