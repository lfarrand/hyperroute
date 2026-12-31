// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dynamic_copper_healer.hpp"
#include "kr/input_sha256.hpp"

#include <array>
#include <cmath>
#include <future>
#include <numbers>
#include <stdexcept>

namespace kr::copper {
namespace {
using I = std::int64_t;
using P = exact::Point;
using Path = std::vector<P>;

void require(bool value) {
    if (!value) throw std::invalid_argument("Invalid dynamic plane geometry or rule");
}

I nm(double um) {
    require(std::isfinite(um) && std::abs(um) <= 1e9);
    return std::llround(um * 1000);
}

P point(Vec2 v) { return {nm(v.x), nm(v.y)}; }

struct Bounds {
    I l, b, r, t;
    bool intersects(const Bounds& o) const { return l <= o.r && o.l <= r && b <= o.t && o.b <= t; }
};
Bounds bounds(const Path& path) {
    require(path.size() >= 3);
    auto p = path.front();
    Bounds box{p.x, p.y, p.x, p.y};
    for (auto q : path) {
        box.l = std::min(box.l, q.x);
        box.b = std::min(box.b, q.y);
        box.r = std::max(box.r, q.x);
        box.t = std::max(box.t, q.y);
    }
    return box;
}

I index(I n, I pitch) { return n / pitch - (n % pitch < 0); }

enum class Role { Outline, Window, Void, Anchor, Gap, Spoke };
struct Ring {
    Role role;
    Path path;
    size_t thermal = 0;
    auto operator<=>(const Ring&) const = default;
};
using Plan = std::vector<Ring>;
// Keep round strokes in their compact analytic form until a dirty tile
// is dispatched. Scanning a snapshot never rebuilds clean tile geometry.
struct Stroke {
    P a, b;
    I radius;
    bool anchor;
    bool operator==(const Stroke&) const = default;
};
struct Inputs {
    Plan rings;
    std::vector<Stroke> strokes;
    bool operator==(const Inputs&) const = default;
};
using Plans = std::map<Tile, Inputs>;

// Circumscribe each cap with tangent half-planes. Take the convex hull of
// both translated caps, so the long sides follow the segment at any angle.
Path envelope(const Shape& s, I gap, bool inner = false) {
    Path path;
    if (s.kind == Shape::Kind::Polygon) {
        require(s.pts.size() == 4);
        for (size_t i = 0; i < 4; ++i) {
            Vec2 p = s.pts[i];
            for (auto j : {(i + 1) % 4, (i + 3) % 4}) {
                auto v = s.pts[i] - s.pts[j];
                require(norm(v) > 0);
                p = p + v * (gap / (1000. * norm(v)));
            }
            path.push_back(point(p));
        }
        return path;
    }
    constexpr int sides = 24;
    constexpr double step = std::numbers::pi / sides;
    static const auto unit = [] {
        std::array<Vec2, sides> u{};
        for (int i = 0; i < sides; ++i) u[i] = {std::cos((2 * i + 1) * step), std::sin((2 * i + 1) * step)};
        return u;
    }();
    I radius = nm(s.r) + gap;
    require(radius > 0);
    double scale = inner ? radius : (radius + 2) / std::cos(step);
    auto cap = [&](P c) {
        for (auto d : unit)
            path.push_back({c.x + std::llround(d.x * scale), c.y + std::llround(d.y * scale)});
    };
    cap(point(s.a));
    if (s.kind == Shape::Kind::Circle || point(s.a) == point(s.b)) return path;
    cap(point(s.b));
    std::sort(path.begin(), path.end());
    Path hull;
    auto chain = [&] {
        auto start = hull.size();
        for (auto p : path) {
            while (hull.size() >= start + 2 && exact::orientation(hull[hull.size() - 2], hull.back(), p) <= 0)
                hull.pop_back();
            hull.push_back(p);
        }
        hull.pop_back();
    };
    chain();
    std::reverse(path.begin(), path.end());
    chain();
    return hull;
}

void prepare(Plans& plans, const KiCadPcb& board, const KiCadZone& z, const std::string& layer,
             const Override& o, I pitch) {
    require(!z.uuid.empty() && !layer.empty());
    const auto clearance = o.clearance_nm.value_or(nm(z.clearance_um));
    const auto count = o.spokes.value_or(4);
    if (o.spoke_width_nm) require(*o.spoke_width_nm > 0 && *o.spoke_width_nm <= 1000000000);
    require(clearance >= 0 && clearance <= 1000000000 && count <= 64);
    auto ring = [](const auto& vertices) {
        Path out;
        for (auto v : vertices) out.push_back(point(v));
        return out;
    };
    Plan base{{Role::Outline, ring(z.outline_um)}};
    for (auto& hole : z.cutouts_um) {
        base.push_back({Role::Void, ring(hole)});
        bounds(base.back().path);
    }
    auto area = bounds(base[0].path);
    I x0 = index(area.l, pitch), x1 = index(area.r - 1, pitch);
    I y0 = index(area.b, pitch), y1 = index(area.t - 1, pitch);
    require(area.r > area.l && area.t > area.b && (x1 - x0 + 1) * double(y1 - y0 + 1) <= 1000000);
    for (I x = x0; x <= x1; ++x)
        for (I y = y0; y <= y1; ++y) {
            require(plans.emplace(Tile{z.uuid, layer, x, y}, Inputs{base, {}}).second);
        }
    auto visit = [&](Bounds box, auto emit) {
        if (!box.intersects(area)) return;
        for (I x = std::max(x0, index(box.l, pitch)); x <= std::min(x1, index(box.r, pitch)); ++x)
            for (I y = std::max(y0, index(box.b, pitch)); y <= std::min(y1, index(box.t, pitch)); ++y)
                emit(plans.at({z.uuid, layer, x, y}));
    };
    auto insert = [&](const Plan& object) {
        visit(bounds(object.front().path), [&](Inputs& input) {
            auto& plan = input.rings;
            auto start = plan.size();
            for (const auto& shape : object) {
                plan.push_back(shape);
                if (shape.role == Role::Gap || shape.role == Role::Spoke) plan.back().thermal = start;
            }
        });
    };
    auto add = [&](const Shape& s, const std::string& net, const KiCadPad* pad = nullptr) {
        bool same = !net.empty() && net == z.net_name;
        if (!pad) {
            P a = point(s.a), b = point(s.b);
            require(nm(s.r) > 0);
            I radius = nm(s.r) + (same ? 0 : clearance);
            // Include the outward rounding allowance on clearance polygons.
            I d = radius + (same ? 0 : 2);
            visit({std::min(a.x, b.x) - d, std::min(a.y, b.y) - d, std::max(a.x, b.x) + d,
                   std::max(a.y, b.y) + d},
                  [&](Inputs& input) { input.strokes.push_back({a, b, radius, same}); });
            return;
        }
        auto mode =
            z.connect_pads_mode == "no" ? Voiding::Isolate
            : z.connect_pads_mode == "yes" || (z.connect_pads_mode == "thru_hole_only" && !pad->drill_um)
                ? Voiding::Solid
                : Voiding::Thermal;
        if (pad->zone_connect)
            mode = *pad->zone_connect == 0   ? Voiding::Isolate
                   : *pad->zone_connect == 2 ? Voiding::Solid
                                             : Voiding::Thermal;
        mode = o.mode.value_or(mode);
        if (!same || mode == Voiding::Isolate) {
            I gap = std::max(clearance, nm(pad->clearance_um.value_or(0)));
            insert({{Role::Void, envelope(s, gap)}});
        } else if (mode == Voiding::Solid) {
            insert({{Role::Anchor, envelope(s, 0, true)}});
        } else {
            auto gap = nm(pad->thermal_gap_um.value_or(z.thermal_gap_um));
            auto width = o.spoke_width_nm.value_or(
                nm(pad->thermal_bridge_width_um.value_or(z.thermal_bridge_width_um)));
            require(gap >= 0 && width > 0 && width <= 1000000000);
            Plan relief{{Role::Gap, envelope(s, gap)}, {Role::Anchor, envelope(s, 0, true)}};
            auto box = s.bbox();
            Vec2 c{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
            double length = norm({box.x1 - box.x0, box.y1 - box.y0}) + gap * .002 + 1;
            for (unsigned i = 0; i < count; ++i) {
                Vec2 d = rotate({1, 0}, 360. * i / count - pad->rotation_deg);
                Vec2 h = Vec2{-d.y, d.x} * (width * .0005);
                auto end = c + d * length;
                relief.push_back({Role::Spoke, {point(c - h), point(end - h), point(end + h), point(c + h)}});
            }
            insert(relief);
        }
    };
    auto trace = [&](const KiCadSegment& s) {
        add(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), s.net_name);
    };
    for (auto& s : board.segments)
        if (s.layer == layer) trace(s);
    for (auto& a : board.arcs)
        if (a.layer == layer)
            for (auto& chord : a.chords(true)) trace(chord);
    for (auto& v : board.vias)
        if (v.spans_layer(layer)) add(Shape::circle(v.position_um, v.size_um / 2), v.net_name);
    for (auto& fp : board.footprints)
        for (auto& p : fp.pads)
            if (p.on_layer(layer)) {
                require(p.pad_shape == "rect" || p.pad_shape == "circle" || p.pad_shape == "oval" ||
                        p.pad_shape == "roundrect");
                add(p.copper_shape_world(), p.net_name, &p);
            }
}

struct Sets {
    std::vector<size_t> parent;
    size_t add() {
        auto n = parent.size();
        parent.push_back(n);
        return n;
    }
    size_t root(size_t i) {
        while (i != parent[i]) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void join(size_t a, size_t b) {
        a = root(a);
        b = root(b);
        parent[std::max(a, b)] = std::min(a, b);
    }
};

struct Span {
    I from, to;
    size_t component;
};
struct Patch {
    std::vector<Polygon> pieces;
    std::vector<char> anchored;
    std::vector<Span> left, right, bottom, top;
};

void stitch(Sets& sets, const std::vector<Span>& a, size_t base, const std::vector<Span>& b, size_t other) {
    size_t j = 0;
    for (auto s : a) {
        while (j < b.size() && b[j].to <= s.from) ++j;
        for (size_t k = j; k < b.size() && b[k].from < s.to; ++k)
            sets.join(base + s.component, other + b[k].component);
    }
}

struct Edge {
    P a, b;
    size_t id;
    long double x(long double y) const { return a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y); }
};

// Even-odd membership per ring. A spoke restores only its own pad gap.
// In particular it can never bridge a foreign clearance or a cutout.
struct Sweep {
    const Plan& plan;
    std::vector<char> inside;
    std::vector<int> spokes;
    int blocks = 0, contacts = 0;
    explicit Sweep(const Plan& p) : plan(p), inside(p.size()), spokes(p.size()) {}
    void toggle(size_t i) {
        int sign = inside[i] ? -1 : 1;
        inside[i] = !inside[i];
        auto id = plan[i].thermal;
        switch (plan[i].role) {
        case Role::Void:
            blocks += sign;
            break;
        case Role::Anchor:
            contacts += sign;
            break;
        case Role::Gap:
            if (!spokes[id]) blocks += sign;
            break;
        case Role::Spoke:
            if (inside[id] && !spokes[id]) --blocks;
            spokes[id] += sign;
            if (inside[id] && !spokes[id]) ++blocks;
            break;
        default:
            break;
        }
    }
    bool copper() const { return inside.front() && inside.back() && !blocks; }
};

Patch heal(const Inputs& input, Bounds tile) {
    Plan plan = input.rings;
    for (auto& stroke : input.strokes) {
        auto um = [](P p) { return Vec2{p.x * .001, p.y * .001}; };
        auto s = Shape::capsule(um(stroke.a), um(stroke.b), stroke.radius * .001);
        plan.push_back({stroke.anchor ? Role::Anchor : Role::Void, envelope(s, 0, stroke.anchor)});
    }
    plan.push_back({Role::Window, {{tile.l, tile.b}, {tile.r, tile.b}, {tile.r, tile.t}, {tile.l, tile.t}}});
    std::vector<Edge> edges;
    std::vector<I> rows{tile.b, tile.t};
    for (size_t i = 0; i < plan.size(); ++i) {
        P a = plan[i].path.back();
        for (auto b : plan[i].path) {
            if (b.y > tile.b && b.y < tile.t) rows.push_back(b.y);
            if (a.y != b.y && std::max(a.y, b.y) > tile.b && std::min(a.y, b.y) < tile.t)
                edges.push_back(a.y < b.y ? Edge{a, b, i} : Edge{b, a, i});
            a = b;
        }
    }
    // Split at order changes as well as vertices. Only the final intersected
    // vertices are rounded to the board's integer nanometre lattice.
    for (auto& e : edges)
        for (auto& f : edges) {
            if (&e == &f) break;
            if (e.id == f.id) continue;
            I lo = std::max({tile.b, e.a.y, f.a.y}), hi = std::min({tile.t, e.b.y, f.b.y});
            if (lo >= hi) continue;
            auto a = e.x(static_cast<long double>(lo)) - f.x(static_cast<long double>(lo)),
                 b = e.x(static_cast<long double>(hi)) - f.x(static_cast<long double>(hi));
            if (a * b < 0) rows.push_back(std::llround(lo + (hi - lo) * a / (a - b)));
        }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    Sets sets;
    Sweep state(plan);
    Patch patch;
    std::vector<std::pair<long double, size_t>> active;
    std::vector<Span> previous, low, high;
    for (size_t row = 1; row < rows.size(); ++row) {
        I b = rows[row - 1], t = rows[row];
        long double mid = (b + t) * .5L;
        active.clear();
        low.clear();
        high.clear();
        for (size_t i = 0; i < edges.size(); ++i) {
            auto& e = edges[i];
            if (e.a.y <= b && e.b.y >= t) active.emplace_back(e.x(mid), i);
        }
        std::sort(active.begin(), active.end());
        const Edge* start = nullptr;
        bool anchor = false;
        for (size_t i = 0; i < active.size(); ++i) {
            auto [x, j] = active[i];
            const Edge& e = edges[j];
            state.toggle(e.id);
            if (i + 1 < active.size() && active[i + 1].first == x) continue;
            if (state.copper()) {
                if (!start) start = &e;
                anchor |= state.contacts > 0;
            } else if (start) {
                auto at = [&](const Edge& edge, I y) {
                    return std::clamp<I>(std::llround(edge.x(static_cast<long double>(y))), tile.l, tile.r);
                };
                I l = at(*start, b), u = at(*start, t), r = std::max(l, at(e, b)), v = std::max(u, at(e, t));
                if (l < r || u < v) {
                    auto id = sets.add();
                    patch.pieces.push_back({b, t, l, r, u, v, id});
                    patch.anchored.push_back(anchor);
                    if (l < r) low.push_back({l, r, id});
                    if (u < v) high.push_back({u, v, id});
                    if (l == tile.l && u == tile.l) patch.left.push_back({b, t, id});
                    if (r == tile.r && v == tile.r) patch.right.push_back({b, t, id});
                }
                start = nullptr;
                anchor = false;
            }
        }
        if (row == 1) patch.bottom = low;
        stitch(sets, previous, 0, low, 0);
        previous.swap(high);
    }
    patch.top = std::move(previous);
    std::vector<size_t> label;
    std::vector<char> anchored;
    for (size_t i = 0; i < patch.pieces.size(); ++i) {
        auto root = sets.root(i);
        if (root == i) {
            label.push_back(anchored.size());
            anchored.push_back(false);
        } else
            label.push_back(label[root]);
        patch.pieces[i].island = label[i];
        anchored[label[i]] |= patch.anchored[i];
    }
    for (auto side : {&patch.left, &patch.right, &patch.top, &patch.bottom})
        for (auto& span : *side) span.component = label[span.component];
    patch.anchored = std::move(anchored);
    return patch;
}

using Cache = std::map<Tile, std::shared_ptr<const Patch>>;

void encode(std::string& bytes, std::uint64_t value) {
    do {
        auto part = value & 127;
        value >>= 7;
        bytes.push_back(char(part | (value ? 128 : 0)));
    } while (value);
}

// Rebuild the small seam graph even for clean tiles. A cut can orphan
// arbitrarily distant copper. Keep the unpruned patches for the inverse edit.
// Digest each tile's canonical visible geometry, then the ordered directory.
// A clean patch can change labels or disappear after a remote disconnection.
struct Leaf {
    std::vector<size_t> labels;
    std::string hash;
};
using Leaves = std::map<Tile, Leaf>;

Fill publish(const Cache& cache, Leaves& leaves) {
    Sets components;
    std::map<Tile, size_t> offsets;
    std::vector<char> anchors;
    for (const auto& [key, p] : cache) {
        auto base = anchors.size();
        offsets.emplace(key, base);
        for (auto a : p->anchored) {
            anchors.push_back(a);
            components.add();
        }
        auto neighbor = key;
        --neighbor.x;
        if (auto i = cache.find(neighbor); i != cache.end())
            stitch(components, p->left, base, i->second->right, offsets.at(neighbor));
        neighbor = key;
        --neighbor.y;
        if (auto i = cache.find(neighbor); i != cache.end())
            stitch(components, p->bottom, base, i->second->top, offsets.at(neighbor));
    }
    Fill out;
    std::vector<size_t> ids(anchors.size());
    for (size_t i = 0; i < anchors.size(); ++i) anchors[components.root(i)] |= anchors[i];
    for (size_t i = 0; i < anchors.size(); ++i) {
        if (components.root(i) != i) continue;
        if (anchors[i])
            ids[i] = ++out.islands;
        else
            ++out.pruned;
    }
    std::string bytes;
    encode(bytes, out.islands);
    encode(bytes, out.pruned);
    for (auto& [key, p] : cache) {
        auto base = offsets.at(key);
        auto& polys = out.polygons[key];
        polys.reserve(p->pieces.size());
        for (auto piece : p->pieces) {
            piece.island = ids[components.root(base + piece.island)];
            if (piece.island) polys.push_back(piece);
        }
        encode(bytes, key.zone.size());
        bytes += key.zone;
        encode(bytes, key.layer.size());
        bytes += key.layer;
        encode(bytes, key.x);
        encode(bytes, key.y);
        encode(bytes, polys.size());
        auto& leaf = leaves[key];
        std::vector<size_t> labels;
        for (size_t i = 0; i < p->anchored.size(); ++i) labels.push_back(ids[components.root(base + i)]);
        if (leaf.hash.empty() || leaf.labels != labels) {
            std::string geometry;
            for (auto& q : polys) {
                encode(geometry, q.island);
                for (I n : {q.bottom, q.top, q.left_bottom, q.right_bottom, q.left_top, q.right_top})
                    encode(geometry, n);
            }
            leaf = {std::move(labels), input_sha256(geometry)};
        }
        bytes += leaf.hash;
    }
    out.sha256 = input_sha256(bytes);
    return out;
}
} // namespace

struct Healer::State {
    Plans plans;
    Cache cache;
    Leaves leaves;
    Fill result;
    std::vector<Tile> dirty;
};

Healer::Healer(I tile_nm) : pitch_(tile_nm), current_(std::make_shared<State>()) {
    require(pitch_ > 0 && pitch_ <= 1000000000);
}

const Fill& Healer::incremental_heal(const KiCadPcb& board, const Overrides& overrides, unsigned workers) {
    auto next = std::make_shared<State>();
    for (const auto& [id, rule] : overrides)
        require(std::any_of(board.zones.begin(), board.zones.end(),
                            [&](const auto& z) { return !z.is_keepout && z.uuid == id; }));
    for (auto& z : board.zones)
        if (!z.is_keepout) {
            auto rule = overrides.find(z.uuid);
            for (auto& layer : z.layers)
                prepare(next->plans, board, z, layer, rule == overrides.end() ? Override{} : rule->second,
                        pitch_);
        }
    for (auto& [key, plan] : next->plans) {
        auto i = current_->plans.find(key);
        if (i != current_->plans.end() && i->second == plan) {
            next->cache.emplace(key, current_->cache.at(key));
            next->leaves.emplace(key, current_->leaves.at(key));
        } else
            next->dirty.push_back(key);
    }
    auto& work = next->dirty;
    std::vector<std::shared_ptr<const Patch>> patches(work.size());
    size_t n = std::min<size_t>(work.size(), std::clamp(workers, 1u, 64u));
    const auto& inputs = next->plans;
    auto run = [&](size_t worker) {
        for (size_t i = worker; i < work.size(); i += n) {
            auto& k = work[i];
            Bounds tile{k.x * pitch_, k.y * pitch_, (k.x + 1) * pitch_, (k.y + 1) * pitch_};
            patches[i] = std::make_shared<Patch>(heal(inputs.at(k), tile));
        }
    };
    std::vector<std::future<void>> tasks;
    for (size_t i = 1; i < n; ++i) tasks.push_back(std::async(std::launch::async, run, i));
    run(0);
    for (auto& task : tasks) task.get();
    for (size_t i = 0; i < work.size(); ++i) next->cache.emplace(work[i], std::move(patches[i]));
    for (auto& [key, patch] : current_->cache)
        if (!inputs.contains(key)) work.push_back(key);
    next->result = publish(next->cache, next->leaves);
    prior_ = current_;
    current_ = std::move(next);
    future_.reset();
    return fill();
}

const Fill& Healer::fill() const { return current_->result; }
const std::vector<Tile>& Healer::dirty_tiles() const { return current_->dirty; }
bool Healer::undo() {
    if (!prior_) return false;
    future_ = std::move(current_);
    current_ = std::move(prior_);
    return true;
}
bool Healer::redo() {
    if (!future_) return false;
    prior_ = std::move(current_);
    current_ = std::move(future_);
    return true;
}

Fill full_refill(const KiCadPcb& board, const Overrides& overrides, unsigned workers, I tile_nm) {
    Healer fresh(tile_nm);
    return fresh.incremental_heal(board, overrides, workers);
}

namespace {
// A filled_polygon represents one connected component. Split T junctions
// before cancelling opposed edges. The remaining cycles bound solid copper
// and holes. Connect those cycles by retracing a tree of interior seams.
class Contour {
    using Line = std::pair<bool, I>;
    struct Event {
        int balance = 0, count = 0;
    };
    std::map<Line, std::map<I, Event>> events;
    std::map<P, size_t> vertices;
    std::vector<P> points;
    std::vector<std::vector<size_t>> paths;
    Sets sets;
    std::vector<std::pair<size_t, size_t>> seams;

    size_t vertex(P p) {
        auto [i, added] = vertices.emplace(p, points.size());
        if (added) {
            points.push_back(p);
            sets.add();
            paths.emplace_back();
        }
        return i->second;
    }
    void edge(P a, P b) {
        if (a == b) return;
        bool vertical = a.x == b.x;
        if (vertical || a.y == b.y) {
            auto& on = events[{vertical, vertical ? a.x : a.y}];
            I from = vertical ? a.y : a.x, to = vertical ? b.y : b.x;
            ++on[from].balance;
            --on[to].balance;
            ++on[std::min(from, to)].count;
            --on[std::max(from, to)].count;
        } else {
            auto from = vertex(a), to = vertex(b);
            paths[from].push_back(to);
            sets.join(from, to);
        }
    }

  public:
    void add(const Polygon& p) {
        P a{p.left_bottom, p.bottom}, b{p.right_bottom, p.bottom};
        P c{p.right_top, p.top}, d{p.left_top, p.top};
        edge(a, b);
        edge(b, c);
        edge(c, d);
        edge(d, a);
    }
    Path walk() {
        for (auto& [line, changes] : events) {
            auto [vertical, at] = line;
            int balance = 0, count = 0;
            size_t last = 0;
            for (auto i = changes.begin(); i != changes.end(); ++i) {
                I v = i->first;
                auto cur = vertex(vertical ? P{at, v} : P{v, at});
                if (i != changes.begin()) {
                    if (balance) {
                        if (balance > 0)
                            paths[last].push_back(cur);
                        else
                            paths[cur].push_back(last);
                        sets.join(last, cur);
                    } else if (count == 2)
                        seams.emplace_back(last, cur);
                }
                balance += i->second.balance;
                count += i->second.count;
                last = cur;
            }
        }
        // A zero winding interval can also be outside the shape. Only use
        // intervals covered twice by incident trapezoids as bridges.
        std::vector<std::vector<size_t>> tree(points.size());
        for (auto [i, j] : seams)
            if (sets.root(i) != sets.root(j)) {
                sets.join(i, j);
                tree[i].push_back(j);
                tree[j].push_back(i);
            }
        std::vector<size_t> degree;
        for (auto& v : tree) degree.push_back(v.size());
        for (size_t i = 0; i < points.size(); ++i) {
            auto v = i;
            while (degree[v] == 1 && paths[v].empty()) {
                degree[v] = 0;
                for (auto w : tree[v])
                    if (degree[w]) {
                        --degree[w];
                        v = w;
                        break;
                    }
            }
        }
        std::vector<size_t> stack;
        for (size_t i = 0; i < points.size(); ++i) {
            if (degree[i])
                for (auto j : tree[i])
                    if (degree[j]) paths[i].push_back(j);
            if (stack.empty() && !paths[i].empty()) stack.push_back(i);
        }
        Path result;
        while (!stack.empty()) {
            auto v = stack.back();
            if (paths[v].empty()) {
                result.push_back(points[v]);
                stack.pop_back();
            } else {
                stack.push_back(paths[v].back());
                paths[v].pop_back();
            }
        }
        require(result.size() >= 4 &&
                std::all_of(paths.begin(), paths.end(), [](auto& p) { return p.empty(); }));
        result.pop_back();
        std::reverse(result.begin(), result.end());
        return result;
    }
};
} // namespace

std::vector<KiCadFilledPolygon> Fill::for_zone(const KiCadZone& zone) const {
    std::map<std::pair<std::string, size_t>, Contour> contours;
    for (auto& [key, group] : polygons)
        if (key.zone == zone.uuid)
            for (auto& p : group) contours[{key.layer, p.island}].add(p);
    std::vector<KiCadFilledPolygon> output;
    for (auto& [key, contour] : contours) {
        auto& poly = output.emplace_back();
        poly.layer = key.first;
        poly.net_name = zone.net_name;
        poly.zone_uuid = zone.uuid;
        for (auto [x, y] : contour.walk()) {
            Vec2 v{x * .001, y * .001};
            poly.pts_um.push_back(v);
            poly.bbox_um.add(v);
        }
    }
    return output;
}
} // namespace kr::copper
