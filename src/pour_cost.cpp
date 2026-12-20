// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "pour_cost.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

#include "kr/board.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/workflow_parity.hpp"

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
        const auto polygons = pcb.root.items.at(z.top_level_index).find_all("polygon");
        for (const auto& name : z.layers) {
            int l = board.layer_index(name);
            if (l < 0) {
                const auto* layer = pcb.find_layer(name);
                if (layer && !layer->user_name.empty()) l = board.layer_index(layer->user_name);
            }
            if (l < 0) continue;
            sweep.regions.push_back({l});
            sweep.add(outer);
            // The native reader stores only the first polygon in outline_um.
            for (std::size_t i = 1; i < polygons.size(); ++i) {
                std::vector<Vec2> hole;
                if (const auto* pts = polygons[i]->find("pts"))
                    for (const auto* p : pts->find_all("xy"))
                        hole.push_back({p->number_at(1) * 1000, -p->number_at(2) * 1000});
                sweep.add(hole, true);
            }
        }
    }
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

double pour_via_pierce_cost(const Board& board, int net_idx, Vec2 pos_dsn_um,
                            int layer_a, int layer_b, double cost_per_layer) {
    return kr::foreign_pour_via_pierce_cost(board, net_idx, pos_dsn_um, layer_a, layer_b, cost_per_layer);
}
}  // namespace kr::detail
