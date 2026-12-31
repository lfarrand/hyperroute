// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/concurrent_project_reconciler.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/zone_refiller.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <future>
#include <stdexcept>

namespace kr::concurrent {
namespace {
using wire::Reader;
using wire::Writer;
using Key = std::pair<Kind, std::string>;
constexpr std::int64_t bound = 10000000000LL;

void check(bool ok) {
    if (!ok) throw std::invalid_argument("invalid concurrent project data");
}

bool bounded(Point p) { return p.x >= -bound && p.x <= bound && p.y >= -bound && p.y <= bound; }
bool rule(Kind k) { return k >= Kind::ECSet && k <= Kind::SCSet; }
bool stroke(Kind k) { return k >= Kind::Track && k <= Kind::Via; }
bool member(const Edit& e, const std::string& net) {
    return std::find(e.nets.begin(), e.nets.end(), net) != e.nets.end();
}

void validate(const Edit& e) {
    check(!e.id.empty() && e.kind >= Kind::Symbol && e.kind <= Kind::Pour);
    check(e.radius >= 0 && e.radius <= bound && e.clearance >= 0 && e.clearance <= bound &&
          e.min_width >= 0 && e.min_width <= bound);
    check(e.points.size() <= 1024 && std::all_of(e.points.begin(), e.points.end(), bounded));
    check(e.nets.size() <= 1024 && std::is_sorted(e.nets.begin(), e.nets.end()) &&
          (e.nets.empty() || !e.nets.front().empty()));
    if (e.kind == Kind::Net) check(e.nets == std::vector{e.id} && (e.erase || !e.text.empty()));
    if (rule(e.kind)) check(!e.scope.empty() && !e.nets.empty());
    if (e.kind >= Kind::Track) check(e.nets.size() == 1 && (e.kind == Kind::Via || !e.scope.empty()));
    if (e.erase) return;
    if (stroke(e.kind)) check(e.radius > 0);
    switch (e.kind) {
    case Kind::Track:
    case Kind::Wire:
        check(e.points.size() == 2 && e.points[0] != e.points[1]);
        break;
    case Kind::Arc:
        check(e.points.size() == 3 && exact::orientation(e.points[0], e.points[1], e.points[2]));
        break;
    case Kind::Placement:
    case Kind::Move:
    case Kind::Via:
        check(e.points.size() == 1);
        break;
    case Kind::Pour:
        check(valid_region(e.points));
        break;
    default:
        break;
    }
}

void put(Writer& w, const Edit& e) {
    validate(e);
    w.number(static_cast<unsigned>(e.kind));
    w.text(e.id);
    w.text(e.scope);
    w.text(e.text);
    w.number(e.nets.size());
    for (auto& net : e.nets) w.text(net);
    w.points(e.points);
    w.number(e.radius);
    w.number(e.clearance);
    w.number(e.min_width);
    w.number(e.erase);
}

Key key_of(const Edit& e) {
    // Copper IDs share a namespace, including conversion from line to arc.
    return {e.kind >= Kind::Track ? Kind::Track : e.kind, e.id};
}

std::string payload(const std::vector<Edit>& edits) {
    check(!edits.empty() && edits.size() <= 128);
    std::set<Key> keys;
    Writer w;
    w.number(edits.size());
    for (const auto& e : edits) {
        check(keys.insert(key_of(e)).second);
        put(w, e);
        check(w.data.size() <= 512 * 1024);
    }
    return w.data;
}

collab::Edit envelope(const std::vector<Edit>& edits) {
    return {"project", collab::UpdateNetProperty{"transaction", input_sha256(payload(edits))}};
}

Vec2 um(Point p) { return {p.x / 1000., p.y / 1000.}; }
Shape polygon(const Polygon& points) {
    std::vector<Vec2> path;
    for (auto p : points) path.push_back(um(p));
    return Shape::polygon(std::move(path));
}
KiCadArc arc(const Edit& e) {
    KiCadArc a;
    a.start_um = um(e.points.front());
    a.mid_um = um(e.points[1]);
    a.end_um = um(e.points.back());
    a.width_um = e.radius / 500.;
    return a;
}

bool same_layer(const Edit& a, const Edit& b) {
    return a.kind == Kind::Via || b.kind == Kind::Via || a.scope == b.scope;
}

bool too_close(const Edit& a, const Edit& b, std::int64_t limit) {
    if (a.kind == Kind::Arc || b.kind == Kind::Arc) {
        if (a.kind != Kind::Arc) return too_close(b, a, limit);
        auto d =
            b.kind == Kind::Arc
                ? arc(a).arc_distance_um(arc(b))
                : arc(a).distance_to_shape_um(Shape::capsule(um(b.points.front()), um(b.points.back()), 0));
        return d < limit / 1000. - kZeroGap;
    }
    const auto p = a.points.front(), q = a.points.back(), r = b.points.front(), s = b.points.back();
    auto hit = [limit](Point x, Point y, Point z) {
        return exact::contact(x, y, z, limit) == exact::Contact::Inside;
    };
    return exact::crossing(p, q, r, s) != exact::Crossing::Apart || hit(p, q, r) || hit(p, q, s) ||
           hit(r, s, p) || hit(r, s, q);
}

struct Copper {
    const Field* field;
    std::int64_t gap, width = 0;
    std::string width_peer, width_cell;
    const Edit& edit() const { return field->edit; }
};
using Objects = std::map<std::string, Copper>;

Objects objects(const Snapshot& s) {
    Objects out;
    for (const auto& [key, f] : s.fields) {
        const auto& e = f.edit;
        if (e.kind < Kind::Track) continue;
        Copper c{&f, e.clearance, 0, {}, {}};
        for (const auto& [cell, rule_field] : s.fields) {
            const auto& r = rule_field.edit;
            if (!rule(r.kind) || !member(r, e.nets.front())) continue;
            c.gap = std::max(c.gap, r.clearance);
            if (r.min_width > c.width) {
                c.width = r.min_width;
                c.width_peer = rule_field.peer;
                c.width_cell = r.id;
            }
        }
        out.emplace(e.id, c);
    }
    return out;
}

// Assign each dirty copper region to one worker. Compare against the entire
// live layer, so a stationary neighbour across a region boundary is included.
void evaluate(Snapshot& next, const Snapshot& prior, const Objects& all, unsigned workers) {
    const auto old = objects(prior);
    std::set<std::string> dirty;
    for (const auto& [id, c] : old)
        if (!all.contains(id)) dirty.insert(id);
    for (const auto& [id, c] : all) {
        auto it = old.find(id);
        if (it == old.end() || *it->second.field != *c.field || it->second.gap != c.gap ||
            it->second.width != c.width || it->second.width_peer != c.width_peer ||
            it->second.width_cell != c.width_cell)
            dirty.insert(id);
    }
    for (auto& h : prior.hazards)
        if (!dirty.contains(h.first) && (h.code == "width" || !dirty.contains(h.second)))
            next.hazards.push_back(h);

    std::vector<std::string> jobs(dirty.begin(), dirty.end());
    const auto n = std::min<std::size_t>(workers, jobs.size());
    auto run = [&](std::size_t i) {
        std::vector<Hazard> local;
        for (; i < jobs.size(); i += n) {
            const auto& id = jobs[i];
            if (!all.contains(id)) continue;
            const auto& a = all.at(id);
            if (!stroke(a.edit().kind)) continue;
            if (2 * a.edit().radius < a.width)
                local.push_back({"width", id, a.width_cell, a.field->peer, a.width_peer, a.width});
            for (auto& [other, b] : all) {
                if (!stroke(b.edit().kind) || (dirty.contains(other) && other <= id) ||
                    !same_layer(a.edit(), b.edit()) || a.edit().nets == b.edit().nets)
                    continue;
                auto gap = std::max(a.gap, b.gap);
                if (too_close(a.edit(), b.edit(), a.edit().radius + b.edit().radius + gap)) {
                    Hazard h{"clearance", id, other, a.field->peer, b.field->peer, gap};
                    if (id > other) {
                        std::swap(h.first, h.second);
                        std::swap(h.first_peer, h.second_peer);
                    }
                    local.push_back(std::move(h));
                }
            }
        }
        return local;
    };
    std::vector<std::future<std::vector<Hazard>>> tasks;
    for (std::size_t i = 0; i < n; ++i)
        tasks.push_back(std::async(n == 1 ? std::launch::deferred : std::launch::async, run, i));
    for (auto& task : tasks) {
        auto result = task.get();
        next.hazards.insert(next.hazards.end(), result.begin(), result.end());
    }
    std::sort(next.hazards.begin(), next.hazards.end());
}

// Rebuild from the outline, never from an already clipped result. Stable
// zone ID breaks priority ties. Uses exact integer-nm kr::zone::refill_zones
// and stitches adjacent trapezoid slabs back into canonical boundary loops.
std::vector<Polygon> stitch_loops(const std::vector<zone::Island>& islands) {
    using Edge = std::pair<Point, Point>;
    std::map<std::int64_t, std::vector<std::int64_t>> x_ys;
    std::vector<Edge> raw;
    for (const auto& isl : islands) {
        for (const auto& tile : isl.tiles) {
            for (std::size_t i = 0; i < tile.size(); ++i) {
                const auto a = tile[i];
                const auto b = tile[(i + 1) % tile.size()];
                if (a == b) continue;
                raw.push_back({{a.x, a.y}, {b.x, b.y}});
                x_ys[a.x].push_back(a.y);
                x_ys[b.x].push_back(b.y);
            }
        }
    }
    for (auto& [x, ys] : x_ys) {
        std::sort(ys.begin(), ys.end());
        ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    }
    // Split vertical edges at shared slab x-vertices so interior boundaries cancel cleanly.
    std::map<Edge, int> counts;
    auto add_edge = [&](Point u, Point v) {
        if (u == v) return;
        auto rev = counts.find({v, u});
        if (rev != counts.end() && rev->second > 0) {
            if (--rev->second == 0) counts.erase(rev);
        } else {
            ++counts[{u, v}];
        }
    };
    for (const auto& [a, b] : raw) {
        if (a.x == b.x) {
            const auto& ys = x_ys.at(a.x);
            if (a.y < b.y) {
                auto it = std::lower_bound(ys.begin(), ys.end(), a.y);
                std::int64_t prev = a.y;
                for (; it != ys.end() && *it <= b.y; ++it) {
                    if (*it > prev) {
                        add_edge({a.x, prev}, {a.x, *it});
                        prev = *it;
                    }
                }
            } else {
                auto it = std::upper_bound(ys.begin(), ys.end(), a.y);
                std::int64_t prev = a.y;
                while (it != ys.begin()) {
                    --it;
                    if (*it < b.y) break;
                    if (*it < prev) {
                        add_edge({a.x, prev}, {a.x, *it});
                        prev = *it;
                    }
                }
            }
        } else {
            add_edge(a, b);
        }
    }
    std::map<Point, std::vector<Point>> adj;
    for (const auto& [e, c] : counts)
        for (int k = 0; k < c; ++k) adj[e.first].push_back(e.second);

    std::vector<Polygon> loops;
    while (!adj.empty()) {
        auto it = adj.begin();
        const Point start = it->first;
        Point cur = start;
        Point prev = it->second.back();
        // Start with the first outgoing edge from start.
        Point nxt = it->second.front();
        it->second.erase(it->second.begin());
        if (it->second.empty()) adj.erase(it);
        Polygon poly;
        poly.push_back(start);
        prev = start;
        cur = nxt;
        while (cur != start) {
            poly.push_back(cur);
            auto nit = adj.find(cur);
            if (nit == adj.end() || nit->second.empty()) break;
            // If multiple outgoing edges meet at a touching vertex, pick the sharpest right turn.
            std::size_t pick = 0;
            if (nit->second.size() > 1) {
                const double dx0 = static_cast<double>(cur.x - prev.x);
                const double dy0 = static_cast<double>(cur.y - prev.y);
                const double in_ang = std::atan2(-dy0, -dx0);
                double best_delta = 1e9;
                for (std::size_t k = 0; k < nit->second.size(); ++k) {
                    const auto cand = nit->second[k];
                    const double out_ang = std::atan2(static_cast<double>(cand.y - cur.y),
                                                      static_cast<double>(cand.x - cur.x));
                    double d = in_ang - out_ang;
                    while (d <= 0.0) d += 6.28318530717958647692;
                    if (d < best_delta) {
                        best_delta = d;
                        pick = k;
                    }
                }
            }
            const Point next_pt = nit->second[pick];
            nit->second.erase(nit->second.begin() + static_cast<std::ptrdiff_t>(pick));
            if (nit->second.empty()) adj.erase(nit);
            prev = cur;
            cur = next_pt;
        }
        // Remove collinear interior vertices.
        Polygon simplified;
        for (std::size_t i = 0; i < poly.size(); ++i) {
            const Point a = poly[(i + poly.size() - 1) % poly.size()];
            const Point b = poly[i];
            const Point c = poly[(i + 1) % poly.size()];
            if (exact::orientation(a, b, c) != 0) simplified.push_back(b);
        }
        if (simplified.size() >= 3) {
            std::rotate(simplified.begin(), std::min_element(simplified.begin(), simplified.end()), simplified.end());
            loops.push_back(std::move(simplified));
        }
    }
    std::sort(loops.begin(), loops.end());
    return loops;
}

void refill(Snapshot& s, const Objects& all) {
    Writer bytes;
    for (const auto& [id, z] : all) {
        if (z.edit().kind != Kind::Pour) continue;
        zone::Board zb;
        std::int64_t min_x = bound, min_y = bound, max_x = -bound, max_y = -bound;
        zone::Ring zring;
        for (auto v : z.edit().points) {
            zring.push_back({v.x, v.y});
            min_x = std::min(min_x, v.x);
            min_y = std::min(min_y, v.y);
            max_x = std::max(max_x, v.x);
            max_y = std::max(max_y, v.y);
        }
        const std::int64_t pad = 1000000;
        zb.edge = {{min_x - pad, min_y - pad}, {max_x + pad, min_y - pad},
                   {max_x + pad, max_y + pad}, {min_x - pad, max_y + pad}};
        zb.edge_clearance_nm = 0;
        zone::Zone main_zone;
        main_zone.id = id;
        main_zone.net = z.edit().nets.front();
        main_zone.layer = z.edit().scope;
        main_zone.outline = std::move(zring);
        main_zone.priority = 1;
        main_zone.clearance_nm = 0;
        main_zone.min_thickness_nm = 0;
        main_zone.islands = zone::IslandPolicy::KeepAll;
        zb.zones.push_back(std::move(main_zone));

        for (const auto& [other, c] : all) {
            const auto& e = c.edit();
            if (!same_layer(z.edit(), e) || e.nets == z.edit().nets) continue;
            const std::int64_t clear = std::max(z.gap, c.gap) + 3;
            if (e.kind == Kind::Pour) {
                if (other < id) {
                    zone::Zone higher;
                    higher.id = other;
                    higher.net = e.nets.front();
                    higher.layer = e.scope;
                    for (auto v : e.points) higher.outline.push_back({v.x, v.y});
                    higher.priority = 2;
                    higher.clearance_nm = clear;
                    higher.min_thickness_nm = 0;
                    higher.islands = zone::IslandPolicy::KeepAll;
                    zb.zones.push_back(std::move(higher));
                }
            } else if (e.kind == Kind::Arc) {
                auto nm = [](Vec2 v) -> zone::Point {
                    return {std::llround(v.x * 1000.0), std::llround(v.y * 1000.0)};
                };
                for (const auto& chord : arc(e).chords(true)) {
                    const std::int64_t diam = 2 * static_cast<std::int64_t>(std::ceil(chord.width_um * 500.0));
                    zb.strokes.push_back({e.nets.front(), z.edit().scope, nm(chord.start_um), nm(chord.end_um),
                                          diam, clear, false});
                }
            } else if (e.kind == Kind::Track) {
                zb.strokes.push_back({e.nets.front(), z.edit().scope,
                                      {e.points[0].x, e.points[0].y}, {e.points[1].x, e.points[1].y},
                                      2 * e.radius, clear, false});
            } else if (e.kind == Kind::Via) {
                zb.strokes.push_back({e.nets.front(), "*",
                                      {e.points[0].x, e.points[0].y}, {e.points[0].x, e.points[0].y},
                                      2 * e.radius, clear, false});
            }
        }
        auto fills = zone::refill_zones(zb, 1);
        auto& rings = s.pours[id];
        if (!fills.empty()) rings = stitch_loops(fills.front().islands);
        bytes.text(id);
        bytes.text(z.edit().scope);
        bytes.text(z.edit().nets.front());
        bytes.number(rings.size());
        for (auto& ring : rings) bytes.points(ring);
    }
    s.poured_sha256 = input_sha256(bytes.data);
}

std::string collision(const Revision& a, const Revision& b) {
    for (const auto& x : a.edits)
        for (const auto& y : b.edits) {
            if (key_of(x) == key_of(y)) return "same field";
            if (x.id == y.id && ((x.kind == Kind::Symbol && x.erase) || (y.kind == Kind::Symbol && y.erase)))
                return "component deletion";
            for (const auto& net : x.nets) {
                if (!member(y, net)) continue;
                if (x.kind == Kind::Net || y.kind == Kind::Net) return "net identity";
                if ((rule(x.kind) && y.kind >= Kind::Track) || (rule(y.kind) && x.kind >= Kind::Track))
                    return "rule and copper";
            }
        }
    return {};
}
} // namespace

void wire::Writer::number(std::uint64_t n) {
    for (int i = 56; i >= 0; i -= 8) data.push_back(static_cast<char>((n >> i) & 255));
}
void wire::Writer::text(std::string_view s) {
    check(s.size() <= 4096);
    number(s.size());
    data.append(s);
}
void wire::Writer::points(const Polygon& p) {
    number(p.size());
    for (auto v : p) {
        number(v.x);
        number(v.y);
    }
}
std::uint64_t wire::Reader::number() {
    check(data.size() >= 8);
    std::uint64_t n = 0;
    for (unsigned char c : data.substr(0, 8)) n = (n << 8) | c;
    data.remove_prefix(8);
    return n;
}
std::size_t wire::Reader::count(std::size_t limit) {
    auto n = number();
    check(n <= limit);
    return static_cast<std::size_t>(n);
}
std::string wire::Reader::text() {
    auto n = count(4096);
    check(n <= data.size());
    std::string s(data.substr(0, n));
    data.remove_prefix(n);
    return s;
}
Polygon wire::Reader::points() {
    Polygon result;
    for (auto n = count(1024); n; --n)
        result.push_back({std::bit_cast<std::int64_t>(number()), std::bit_cast<std::int64_t>(number())});
    return result;
}
void wire::Reader::finish() const { check(data.empty()); }

std::string Revision::encode() const {
    Writer w;
    w.text(id.peer_id);
    w.number(id.lamport_tick);
    w.number(id.seq);
    w.number(parents.size());
    for (auto& p : parents) w.text(p);
    w.text(hash);
    return w.data + payload(edits);
}
Revision Revision::decode(std::string_view bytes) {
    Reader r{bytes};
    Revision rev;
    rev.id.peer_id = r.text();
    rev.id.lamport_tick = r.number();
    rev.id.seq = r.number();
    for (auto n = r.count(CausalOpLog::max_peers); n; --n) rev.parents.push_back(r.text());
    rev.hash = r.text();
    for (auto n = r.count(128); n; --n) {
        Edit e;
        e.kind = static_cast<Kind>(r.count(static_cast<unsigned>(Kind::Pour)));
        e.id = r.text();
        e.scope = r.text();
        e.text = r.text();
        for (auto m = r.count(1024); m; --m) e.nets.push_back(r.text());
        e.points = r.points();
        e.radius = r.count(bound);
        e.clearance = r.count(bound);
        e.min_width = r.count(bound);
        e.erase = r.count(1);
        rev.edits.push_back(std::move(e));
    }
    r.finish();
    payload(rev.edits);
    return rev;
}

bool valid_region(const Polygon& p) {
    if (p.size() < 3 || p.size() > 1024 || !std::all_of(p.begin(), p.end(), bounded)) return false;
    for (std::size_t i = 0; i < p.size(); ++i) {
        auto next = (i + 1) % p.size();
        if (p[i] == p[next]) return false;
        for (auto j = i + 1; j < p.size(); ++j) {
            auto end = (j + 1) % p.size();
            const auto expected = next == j || end == i ? exact::Crossing::Touch : exact::Crossing::Apart;
            if (exact::crossing(p[i], p[next], p[j], p[end]) != expected) return false;
        }
    }
    return true;
}

bool touches(const Edit& e, const Polygon& p) {
    validate(e);
    if (e.erase || e.kind < Kind::Placement) return false;
    auto region = polygon(p);
    if (e.kind == Kind::Pour) return dist_shape_shape(polygon(e.points), region) <= kZeroGap;
    auto distance = e.kind == Kind::Arc
                        ? arc(e).distance_to_shape_um(region)
                        : dist_segment_shape(um(e.points.front()), um(e.points.back()), region);
    return distance <= e.radius / 1000. + kZeroGap;
}

ProjectReconciler::ProjectReconciler(std::string_view genesis, unsigned workers)
    : log_(genesis), base_(input_sha256(genesis)), workers_(std::clamp(workers, 1u, 32u)) {
    reconcile();
}

Revision ProjectReconciler::propose(const std::string& peer, std::vector<Edit> edits) const {
    auto copy = log_;
    auto op = copy.append(peer, envelope(edits));
    return {op.op_id, op.parent_op_hashes, std::move(edits), op.hash};
}

collab::Receipt ProjectReconciler::receive(const Revision& r) {
    collab::Receipt status;
    try {
        status = log_.receive({r.id, r.parents, envelope(r.edits), r.hash});
    } catch (const std::invalid_argument&) {
        return collab::Receipt::Invalid;
    }
    if (status == collab::Receipt::Accepted || status == collab::Receipt::Buffered)
        revisions_.emplace(r.hash, r);
    if (status == collab::Receipt::Accepted) reconcile();
    return status;
}

std::vector<Revision> ProjectReconciler::history() const {
    std::vector<Revision> result;
    for (auto& op : log_.operations()) result.push_back(revisions_.at(op.hash));
    std::sort(result.begin(), result.end(), [](auto& a, auto& b) { return a.id < b.id; });
    return result;
}

void ProjectReconciler::reconcile() {
    const auto ordered = history();
    Snapshot s;
    std::set<std::string> held;
    std::map<std::string, collab::Clock> clocks;
    Writer board, project;
    board.text(base_);
    project.text(base_);
    for (const auto& r : ordered) {
        project.text(r.hash);
        auto& seen = clocks[r.hash];
        for (auto& p : r.parents)
            for (auto& [peer, seq] : clocks.at(p)) seen[peer] = std::max(seen[peer], seq);
        for (const auto& earlier : ordered) {
            if (earlier.id == r.id) break;
            if (seen[earlier.id.peer_id] >= earlier.id.seq) continue;
            auto reason = collision(earlier, r);
            if (reason.empty()) continue;
            s.conflicts.push_back({earlier.hash, r.hash, reason});
            held.insert(earlier.hash);
            held.insert(r.hash);
        }
        seen[r.id.peer_id] = r.id.seq;
    }
    // A net may originate on the base board. Only an explicit deletion
    // makes its stable ID unavailable. Check the batch as a whole, allowing
    // copper to be removed or reassigned in the same revision as its net.
    std::map<std::string, std::string> deleted;
    for (const auto& r : ordered) {
        if (held.contains(r.hash)) continue;
        auto tombstones = deleted;
        std::set<Key> replaced;
        for (const auto& e : r.edits) {
            replaced.insert(key_of(e));
            if (e.kind != Kind::Net) continue;
            if (e.erase)
                tombstones[e.id] = r.hash;
            else
                tombstones.erase(e.id);
        }
        auto orphan = [&](const Edit& e, const std::string& source) {
            if (e.erase || e.kind == Kind::Net) return false;
            for (auto& net : e.nets) {
                if (!tombstones.contains(net)) continue;
                s.conflicts.push_back({tombstones.at(net), source, "deleted net"});
                return true;
            }
            return false;
        };
        if (!tombstones.empty()) {
            bool blocked = false;
            for (const auto& e : r.edits) blocked |= orphan(e, r.hash);
            for (const auto& [key, f] : s.fields)
                if (!replaced.contains(key_of(f.edit))) blocked |= orphan(f.edit, f.revision);
            if (blocked) continue;
        }
        deleted = std::move(tombstones);
        for (const auto& e : r.edits) {
            if (e.kind >= Kind::Track) {
                for (Kind k : {Kind::Track, Kind::Arc, Kind::Via, Kind::Pour}) s.fields.erase({k, e.id});
            } else if (e.erase) {
                s.fields.erase({e.kind, e.id});
            }
            if (!e.erase) s.fields[{e.kind, e.id}] = {e, r.id.peer_id, r.hash};
        }
    }
    for (const auto& [key, f] : s.fields)
        if (f.edit.kind >= Kind::Placement) put(board, f.edit);
    auto all = objects(s);
    evaluate(s, state_, all, workers_);
    refill(s, all);
    board.text(s.poured_sha256);
    s.board_sha256 = input_sha256(board.data);
    project.text(s.board_sha256);
    s.project_sha256 = input_sha256(project.data);
    state_ = std::move(s);
}

} // namespace kr::concurrent
