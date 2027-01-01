// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_dfx_engine.hpp"

#include "kr/zone_refiller.hpp"

#include <future>
#include <iterator>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>

namespace kr::dfx {
namespace {

bool copper(Kind k) { return k == Kind::Trace || k == Kind::Copper || k == Kind::Pad || k == Kind::Via; }

bool intersects(Box a, Box b) { return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1; }

Box bounds(const Feature& f) {
    auto box = f.solid.bbox();
    for (const auto& spoke : f.spokes) box.add(spoke.bbox());
    // A zone owns the complete contact check. Include the refiller's clearance,
    // minimum-width opening and possible spoke extensions on either side.
    if (f.kind == Kind::Zone) {
        const auto& z = f.relief;
        return box.inflated(z.clearance_um + z.min_thickness_um + z.gap_um + z.width_um + 0.01);
    }
    return box;
}

void validate(const Feature& f) {
    auto valid = [](Vec2 v) { return std::abs(v.x) <= 1500000 && std::abs(v.y) <= 1500000; };
    auto solid = [&](const Shape& s) {
        if (s.kind == Shape::Kind::Polygon)
            return s.pts.size() >= 3 && std::all_of(s.pts.begin(), s.pts.end(), valid);
        return s.r > 0 && s.r <= 750000 && valid(s.a) && valid(s.b);
    };
    if (f.id.empty() || f.layer.empty() || !solid(f.solid) || !(f.height_um >= 0) ||
        !std::isfinite(f.height_um) || (f.kind == Kind::Trace && f.solid.kind != Shape::Kind::Capsule))
        throw std::invalid_argument("Invalid inspection feature");
    if (f.kind == Kind::Zone) {
        if (f.solid.kind != Shape::Kind::Polygon || f.net.empty())
            throw std::invalid_argument("Expected zone polygon and net");
        for (const auto& h : f.solid.holes)
            if (h.kind != Shape::Kind::Polygon || !h.holes.empty() || !solid(h))
                throw std::invalid_argument("Invalid zone cutout");
        const auto& z = f.relief;
        for (double v : {z.clearance_um, z.gap_um, z.width_um, z.min_thickness_um})
            if (!(v >= 0 && v <= 1500000)) throw std::invalid_argument("Invalid zone limit");
    } else if (!f.solid.holes.empty()) {
        throw std::invalid_argument("Expected solid inspection feature");
    }
    for (const auto& s : f.spokes)
        if (s.kind != Shape::Kind::Capsule || !s.holes.empty() || !solid(s))
            throw std::invalid_argument("Invalid thermal bridge");
}

Vec2 closest(Vec2 p, Vec2 a, Vec2 b) {
    Vec2 d = b - a;
    return dot(d, d) == 0 ? a : a + d * std::clamp(dot(p - a, d) / dot(d, d), 0., 1.);
}

template <class F> void edges(const Shape& s, F visit) {
    if (s.kind != Shape::Kind::Polygon) {
        visit(s.a, s.kind == Shape::Kind::Circle ? s.a : s.b);
        return;
    }
    auto a = s.pts.back();
    for (auto b : s.pts) {
        visit(a, b);
        a = b;
    }
}

// Closest boundary witnesses on the actual segments, including crossings.
// For overlapping solids choose a point in their common interval.
Vec2 witness(const Shape& a, const Shape& b) {
    double best = std::numeric_limits<double>::infinity();
    Vec2 x, y;
    auto test = [&](Vec2 p, Vec2 q) {
        auto d = norm(q - p);
        if (d < best) {
            x = p;
            y = q;
            best = d;
        }
    };
    edges(a, [&](Vec2 p, Vec2 q) {
        edges(b, [&](Vec2 r, Vec2 s) {
            test(p, closest(p, r, s));
            test(q, closest(q, r, s));
            test(closest(r, p, q), r);
            test(closest(s, p, q), s);
            auto det = cross(q - p, s - r);
            if (det != 0 && segments_intersect(p, q, r, s)) {
                auto t = p + (q - p) * (cross(r - p, s - r) / det);
                test(t, t);
            }
        });
    });
    if (best == 0 || point_in_shape(x, b)) return x;
    if (point_in_shape(y, a)) return y;
    return x + (y - x) * ((best + a.r - b.r) / (2 * best));
}

using Report = std::vector<Finding>;
void add(Report& out, Defect k, const Feature& a, const std::string& b, Vec2 p, double got, double want,
         bool width = false) {
    out.push_back({k, a.id, b, a.layer, p.x, p.y, got, want, width});
}

void angle(Report& out, const Feature& a, const std::string& b, Vec2 p, Vec2 u, Vec2 v, const Rules& r) {
    double deg = std::atan2(std::abs(cross(u, v)), dot(u, v)) * 180 / std::numbers::pi;
    if (deg > 0 && deg < r.min_angle_deg) add(out, Defect::AcidTrap, a, b, p, deg, r.min_angle_deg);
}

void single(Report& out, const Feature& a, const Rules& r) {
    const Shape& s = a.solid;
    if (!copper(a.kind) && a.kind != Kind::Zone) return;
    if (s.kind != Shape::Kind::Polygon) {
        if (2 * s.r < r.min_copper_sliver_um)
            add(out, Defect::CopperSliver, a, "", s.a, 2 * s.r, r.min_copper_sliver_um);
        return;
    }
    // A cutout reverses the copper side of its contour. Test necks both
    // within one ring and between a cutout and any other contour.
    auto inspect = [&](const Shape& contour) {
        const auto& pts = contour.pts;
        const auto n = pts.size();
        double area = 0;
        for (size_t i = 0; i < n; ++i) area += cross(pts[i], pts[(i + 1) % n]);
        if (&contour != &s) area = -area;
        for (size_t i = 0; i < n; ++i) {
            Vec2 p = pts[i], u = pts[(i + n - 1) % n] - p, v = pts[(i + 1) % n] - p;
            if (cross(u, v) * area > 0) angle(out, a, "", p, u, v, r);
            auto neck = [&](const Shape& other) {
                const auto& poly = other.pts;
                for (size_t j = 0; j < poly.size(); ++j) {
                    const auto next = (j + 1) % poly.size();
                    if (&other == &contour && (j == i || next == i)) continue;
                    const auto q = closest(p, poly[j], poly[next]);
                    const auto w = norm(p - q);
                    if (w > kZeroGap && w < r.min_copper_sliver_um && point_in_shape((p + q) * 0.5, s))
                        add(out, Defect::CopperSliver, a, "", (p + q) * 0.5, w, r.min_copper_sliver_um);
                }
            };
            neck(s);
            for (const auto& hole : s.holes) neck(hole);
        }
    };
    inspect(s);
    for (const auto& hole : s.holes) inspect(hole);
}

void pair_check(Report& out, const Feature& a, const Feature& b, const Rules& r) {
    const auto& s = a.solid;
    const auto& t = b.solid;
    auto gap = [&](Defect k, double limit, bool overlap = false) {
        auto d = dist_shape_shape(s, t);
        if (overlap ? d <= kZeroGap || d < limit : d > kZeroGap && d < limit)
            add(out, k, a, b.id, witness(s, t), d, limit);
    };
    if (copper(a.kind) && copper(b.kind) && !a.net.empty() && a.net == b.net) {
        gap(Defect::CopperSliver, r.min_copper_sliver_um);
        if (a.kind == Kind::Trace && b.kind == Kind::Trace) {
            Vec2 u = s.b - s.a, v = t.b - t.a;
            double determinant = cross(u, v);
            if (determinant != 0 && segments_intersect(s.a, s.b, t.a, t.b)) {
                // A junction can lie in the middle of either trace. Test
                // the incident rays, including both sides of a T branch.
                Vec2 p = s.a + u * (cross(t.a - s.a, v) / determinant);
                for (auto x : {s.a, s.b})
                    for (auto y : {t.a, t.b})
                        if (norm(x - p) > kZeroGap && norm(y - p) > kZeroGap)
                            angle(out, a, b.id, p, x - p, y - p, r);
            }
        }
    }
    if (a.kind == Kind::MaskOpening && b.kind == Kind::MaskOpening) gap(Defect::MaskDam, r.min_mask_dam_um, true);
    auto land = [](Kind k) { return k == Kind::Pad || k == Kind::Hole || k == Kind::Via; };
    if ((a.kind == Kind::Silk && land(b.kind)) || (b.kind == Kind::Silk && land(a.kind)))
        gap(Defect::SilkOverlap, 0, true);
    auto obstacle = [&](const Feature& probe, const Feature& f) {
        return probe.kind == Kind::Probe && probe.probe_target != f.id &&
               (land(f.kind) || f.kind == Kind::Probe || (f.kind == Kind::Body && f.height_um > r.tall_body_um));
    };
    if (obstacle(a, b) || obstacle(b, a))
        gap(Defect::ProbeClearance, r.probe_margin_um, true);
}

using Neighbours = std::vector<const Feature*>;

void thermal(Report& out, const Feature& a, const Neighbours& items, const Rules& r) {
    int count = 0;
    auto box = a.solid.bbox();
    Vec2 center{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
    for (auto& spoke : a.spokes) {
        if (dist_point_shape(spoke.a, a.solid) > kZeroGap || point_in_shape(spoke.b, a.solid)) continue;
        Vec2 pinch = spoke.b;
        auto reach = spoke.bbox().inflated(r.thermal_clearance_um);
        double width = 2 * spoke.r;
        for (const auto* f : items) {
            if (f->layer != a.layer || !intersects(reach, bounds(*f)) ||
                !(f->kind == Kind::Hole || (copper(f->kind) && f->net != a.net)))
                continue;
            double free = dist_segment_shape(spoke.a, spoke.b, f->solid) - r.thermal_clearance_um;
            // Effective width is the largest centered strip still clear
            // of every obstacle along the entire bridge.
            double available = 2 * std::max(0., free);
            if (available < width) {
                width = available;
                pinch = closest(witness(spoke, f->solid), spoke.a, spoke.b);
            }
        }
        if (width >= r.min_thermal_width_um && width > 0)
            ++count;
        else
            add(out, Defect::StarvedThermal, a, "", pinch, width, r.min_thermal_width_um, true);
    }
    if (count < r.min_thermal_spokes)
        add(out, Defect::StarvedThermal, a, "", center, count, r.min_thermal_spokes);
}

zone::Nm nm(double um) { return std::llround(um * 1000); }
zone::Point native(Vec2 v) { return {nm(v.x), nm(v.y)}; }
zone::Ring ring(const Shape& s) {
    zone::Ring result;
    for (auto p : s.pts) result.push_back(native(p));
    return result;
}

zone::Zone plane(const Feature& f, const Rules& r) {
    zone::Zone z;
    z.id = f.id;
    z.net = f.net;
    z.layer = f.layer;
    z.outline = ring(f.solid);
    for (const auto& cut : f.solid.holes) z.cutouts.push_back(ring(cut));
    z.priority = f.relief.priority;
    z.clearance_nm = nm(std::max(f.relief.clearance_um, r.thermal_clearance_um));
    z.thermal_gap_nm = nm(f.relief.gap_um);
    z.spoke_width_nm = nm(f.relief.width_um);
    z.min_thickness_nm = nm(f.relief.min_thickness_um);
    z.min_spokes = std::min(4, r.min_thermal_spokes);
    return z;
}

// A bridge can terminate on another bridge. Include both lanes, the
// erosion and regrowth of the pour, and the obstacle clearance. Other
// zones already include their own clearance in their indexed bounds.
double contact_reach(const Feature& owner, const Rules& r) {
    const auto& z = owner.relief;
    return 2 * (z.gap_um + z.width_um + z.min_thickness_um) +
           std::max(z.clearance_um, r.thermal_clearance_um) + 0.01;
}

// A changed zone needs every contact. A local copper edit needs only the
// specified pad. Keep complete zone outlines and priority cuts in both cases.
void refill(Report& out, const Feature& owner, const Neighbours& items, const Rules& r,
            const Feature* target = nullptr) {
    zone::Board board;
    board.zones.push_back(plane(owner, r));
    board.edge = board.zones.front().outline;
    std::map<std::string, Vec2> lands;
    for (const auto* f : items) {
        if (f == &owner) continue;
        const auto& s = f->solid;
        if (f->kind == Kind::Zone) {
            board.zones.push_back(plane(*f, r));
        } else if (f->kind == Kind::Pad) {
            const auto b = s.bbox();
            const Vec2 at{(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2};
            zone::Pad p;
            p.id = f->id;
            p.net = f->net;
            p.layer = f->layer;
            p.at = native(at);
            p.width_nm = nm(b.x1 - b.x0);
            p.height_nm = nm(b.y1 - b.y0);
            if (s.kind == Shape::Kind::Polygon) {
                p.core = ring(s);
            } else {
                p.core = {native(s.a), native(s.kind == Shape::Kind::Circle ? s.a : s.b)};
                p.radius_nm = nm(s.r);
            }
            if (f->relief.solid_pad) p.connection = zone::Connection::Solid;
            else if ((!target || target == f) && f->net == owner.net &&
                     dist_shape_shape(s, owner.solid) <= kZeroGap)
                lands.emplace(p.id, at);
            board.pads.push_back(std::move(p));
        } else if (copper(f->kind) || f->kind == Kind::Hole) {
            if (s.kind == Shape::Kind::Polygon) {
                if (f->net != owner.net || f->kind == Kind::Hole)
                    board.keepouts.push_back({f->layer, ring(s), board.zones.front().clearance_nm});
            } else {
                board.strokes.push_back({f->net, f->layer, native(s.a),
                                         native(s.kind == Shape::Kind::Circle ? s.a : s.b),
                                         nm(2 * s.r), 0, f->kind == Kind::Hole});
            }
        }
    }
    const auto fills = zone::refill_zones(board);
    for (const auto& contact : fills.front().contacts) {
        const auto at = lands.find(contact.pad);
        if (at == lands.end()) continue;
        // The refiller also returns zero for an isolated land. Only count
        // requested thermal connections that intersect this zone.
        int count = contact.resolved_spokes;
        // A cut can reduce a bridge to the zone minimum. The second
        // edge spans the actual width of each axial lane from item 848.
        for (const auto& lane : contact.lanes) {
            const auto width = std::max(std::abs(lane[2].x - lane[1].x), std::abs(lane[2].y - lane[1].y));
            if (width < nm(r.min_thermal_width_um)) --count;
        }
        if (count < r.min_thermal_spokes)
            add(out, Defect::StarvedThermal, owner, contact.pad, at->second, count, r.min_thermal_spokes);
    }
}

bool same_shape(const Shape& a, const Shape& b) {
    auto same = [](Vec2 p, Vec2 q) { return p.x == q.x && p.y == q.y; };
    return a.kind == b.kind && same(a.a, b.a) && same(a.b, b.b) && a.r == b.r &&
           std::ranges::equal(a.pts, b.pts, same) && std::ranges::equal(a.holes, b.holes, same_shape);
}

bool same_feature(const Feature& a, const Feature& b) {
    return a.kind == b.kind && a.layer == b.layer && a.net == b.net && a.height_um == b.height_um &&
           a.relief == b.relief && a.probe_target == b.probe_target && same_shape(a.solid, b.solid) &&
           std::ranges::equal(a.spokes, b.spokes, same_shape);
}

template <class Check>
Report evaluate(const Neighbours& work, unsigned workers, Check check) {
    const auto n = std::min<std::size_t>(std::clamp(workers, 1u, 64u), work.size());
    auto run = [&](std::size_t worker) {
        Report out;
        for (auto i = worker; i < work.size(); i += n) check(out, *work[i]);
        return out;
    };
    std::vector<std::future<Report>> tasks;
    for (std::size_t i = 1; i < n; ++i) tasks.push_back(std::async(std::launch::async, run, i));
    auto result = run(0);
    for (auto& task : tasks) {
        auto part = task.get();
        result.insert(result.end(), part.begin(), part.end());
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

using Tile = std::pair<int, int>;
// Keep large pours and long diagonal strokes in one overflow bucket.
constexpr Tile overflow{-1000000, -1000000};

template <class Visit>
bool tiles(Box b, Visit visit) {
    auto cell = [](double u) { return static_cast<int>(std::floor(u / 1000)); };
    const auto x0 = cell(b.x0), x1 = cell(b.x1), y0 = cell(b.y0), y1 = cell(b.y1);
    if (static_cast<long long>(x1 - x0 + 1) * (y1 - y0 + 1) > 4096) {
        visit(overflow);
        return false;
    }
    for (int x = x0; x <= x1; ++x)
        for (int y = y0; y <= y1; ++y) visit(Tile{x, y});
    return true;
}

void validate_rules(const Rules& rules) {
    for (auto v :
         {rules.min_angle_deg, rules.min_copper_sliver_um, rules.min_mask_dam_um, rules.min_thermal_width_um,
          rules.thermal_clearance_um, rules.tall_body_um, rules.probe_margin_um})
        if (!(v >= 0 && v <= 1500000)) throw std::invalid_argument("Invalid inspection limit");
    if (rules.min_angle_deg > 180 || rules.min_thermal_spokes < 0)
        throw std::invalid_argument("Invalid inspection rule");
}
} // namespace

std::string_view Finding::citation() const {
    switch (defect) {
    case Defect::AcidTrap: return "DFx.min_angle_deg";
    case Defect::CopperSliver: return "DFx.min_copper_sliver_um";
    case Defect::MaskDam: return "DFx.min_mask_dam_um";
    case Defect::SilkOverlap: return "DFx.silk_over_pad_or_hole";
    case Defect::StarvedThermal: return bridge_width ? "DFx.min_thermal_width_um" : "DFx.min_thermal_spokes";
    case Defect::ProbeClearance: return "DFx.probe_margin_um";
    }
    throw std::invalid_argument("Unknown DFx defect");
}

LiveEngine::LiveEngine(Rules rules) : rules_(rules) { validate_rules(rules); }

bool LiveEngine::suppress(const Finding& f) {
    return std::binary_search(findings_.begin(), findings_.end(), f) && suppressed_.insert(f).second;
}

const std::vector<Finding>& LiveEngine::refresh(const Transaction& tx, unsigned workers) {
    const auto& r = rules_;
    const double halo = std::max({r.min_copper_sliver_um, r.min_mask_dam_um, r.thermal_clearance_um,
                                  r.probe_margin_um, kZeroGap}) + kZeroGap;
    Ids edited, mutated;
    decltype(scene_) pending;
    decltype(tiles_) additions;
    for (const auto& id : tx.erase) {
        if (id.empty() || !edited.insert(id).second) throw std::invalid_argument("Invalid inspection deletion");
        if (scene_.contains(id)) mutated.insert(id);
    }
    for (const auto& f : tx.put) {
        validate(f);
        if (!edited.insert(f.id).second) throw std::invalid_argument("Duplicate inspection edit");
        const auto old = scene_.find(f.id);
        if (old == scene_.end() || !same_feature(old->second, f)) mutated.insert(f.id);
        pending.emplace(f.id, f);
        tiles(bounds(f), [&](Tile t) { additions[t].insert(f.id); });
    }

    // Query the settled index and the transaction overlay. An edited ID
    // always shadows its old geometry, including on a layer change.
    auto nearby = [&](const Feature& a, double extra = 0) {
        Ids ids;
        const Box reach = bounds(a).inflated(std::max(extra, halo));
        auto search = [&](const auto& index, const auto& scene, bool prior) {
            auto consider = [&](const std::string& id) {
                if (a.id == id || (prior && edited.contains(id))) return;
                const auto& b = scene.at(id);
                if (a.layer == b.layer && intersects(reach, bounds(b))) ids.insert(id);
            };
            auto bucket = [&](Tile t) {
                auto pos = index.find(t);
                if (pos != index.end())
                    for (const auto& id : pos->second) consider(id);
            };
            if (tiles(reach, bucket)) bucket(overflow);
            else
                for (const auto& entry : scene) consider(entry.first);
        };
        search(tiles_, scene_, true);
        search(additions, pending, false);
        Neighbours result;
        for (const auto& id : ids) result.push_back(&(edited.contains(id) ? pending : scene_).at(id));
        return result;
    };

    Ids affected = edited;
    auto invalidate = [&](const Feature& f) {
        if (!copper(f.kind) && f.kind != Kind::Hole && f.kind != Kind::Zone) return;
        double radius = 0;
        for (const auto* b : nearby(f)) {
            if (b->kind == Kind::Thermal) affected.insert(b->id);
            if (b->kind == Kind::Zone && !edited.contains(b->id))
                radius = std::max(radius, contact_reach(*b, r));
        }
        if (radius > 0)
            for (const auto* b : nearby(f, radius))
                if (b->kind == Kind::Pad && !b->relief.solid_pad) affected.insert(b->id);
    };
    // On the initial load all features are already in the work list.
    if (!scene_.empty()) {
        for (const auto& id : edited) {
            if (scene_.contains(id)) invalidate(scene_.at(id));
            if (pending.contains(id)) invalidate(pending.at(id));
        }
    }
    Neighbours work;
    for (const auto& id : affected) {
        const auto& scene = edited.contains(id) ? pending : scene_;
        if (scene.contains(id)) work.push_back(&scene.at(id));
    }
    auto changes = evaluate(work, workers, [&](Report& out, const Feature& a) {
        single(out, a, r);
        const auto adjacent = nearby(a);
        if (a.kind == Kind::Thermal) return thermal(out, a, adjacent, r);
        if (a.kind == Kind::Zone) return refill(out, a, adjacent, r);
        for (const auto* b : adjacent) {
            if (b->kind == Kind::Zone && a.kind == Kind::Pad && !a.relief.solid_pad && a.net == b->net &&
                !edited.contains(b->id) && dist_shape_shape(a.solid, b->solid) <= kZeroGap) {
                auto local = nearby(a, contact_reach(*b, r));
                local.insert(std::ranges::lower_bound(local, a.id, {}, &Feature::id), &a);
                refill(out, *b, local, r, &a);
            }
            if (a.id < b->id) pair_check(out, a, *b, r);
            else if (!affected.contains(b->id)) pair_check(out, *b, a, r);
        }
    });
    Report next;
    auto retain = [&](const Finding& f) { return !affected.contains(f.first) && !affected.contains(f.second); };
    std::ranges::copy_if(findings_, std::back_inserter(next), retain);
    const auto kept = next.size();
    next.insert(next.end(), changes.begin(), changes.end());
    std::inplace_merge(next.begin(), next.begin() + kept, next.end());

    // A blocker can change while the reported count and centre stay equal.
    // Inspect both versions at this particular land, even for a large zone.
    auto expired = [&](const Finding& hit) {
        if (mutated.contains(hit.first) || mutated.contains(hit.second) ||
            !std::binary_search(next.begin(), next.end(), hit)) return true;
        if (hit.defect != Defect::StarvedThermal ||
            (!affected.contains(hit.first) && !affected.contains(hit.second))) return false;
        const auto& owner = scene_.at(hit.first);
        auto blocks = [&](const Feature& f) {
            if (f.layer != owner.layer) return false;
            if (owner.kind == Kind::Thermal) {
                if (f.kind != Kind::Hole && (!copper(f.kind) || f.net == owner.net)) return false;
                for (const auto& s : owner.spokes)
                    if (dist_shape_shape(f.solid, s) <= r.thermal_clearance_um) return true;
                return false;
            }
            if (!copper(f.kind) && f.kind != Kind::Hole && f.kind != Kind::Zone) return false;
            const auto& pad = scene_.at(hit.second);
            if (f.net == owner.net && (f.kind == Kind::Trace || f.kind == Kind::Via || f.kind == Kind::Copper))
                return false;
            return intersects(bounds(f), bounds(pad).inflated(contact_reach(owner, r)));
        };
        for (const auto& id : mutated)
            if ((scene_.contains(id) && blocks(scene_.at(id))) || (pending.contains(id) && blocks(pending.at(id))))
                return true;
        return false;
    };
    std::erase_if(suppressed_, expired);

    // Commit only after all workers and the native refill have succeeded.
    for (const auto& id : edited) {
        auto old = scene_.find(id);
        if (old == scene_.end()) continue;
        tiles(bounds(old->second), [&](Tile t) {
            auto& bucket = tiles_.at(t);
            bucket.erase(id);
            if (bucket.empty()) tiles_.erase(t);
        });
        scene_.erase(old);
    }
    scene_.merge(pending);
    tiles_.merge(additions);
    for (auto& [t, ids] : additions) tiles_.at(t).merge(ids);
    findings_.swap(next);
    inspected_ = work.size();
    return findings_;
}

Report full_dfx(const std::vector<Feature>& scene, Rules rules, unsigned workers) {
    validate_rules(rules);
    Neighbours all;
    for (const auto& f : scene) {
        validate(f);
        all.push_back(&f);
    }
    std::ranges::sort(all, {}, &Feature::id);
    if (std::ranges::adjacent_find(all, {}, &Feature::id) != all.end())
        throw std::invalid_argument("Duplicate inspection feature");
    return evaluate(all, workers, [&](Report& out, const Feature& a) {
        single(out, a, rules);
        Neighbours layer;
        for (const auto* b : all) {
            if (&a == b || a.layer != b->layer) continue;
            if (a.kind == Kind::Thermal || a.kind == Kind::Zone) layer.push_back(b);
            else if (a.id < b->id) pair_check(out, a, *b, rules);
        }
        if (a.kind == Kind::Thermal) thermal(out, a, layer, rules);
        if (a.kind == Kind::Zone) refill(out, a, layer, rules);
    });
}
} // namespace kr::dfx
