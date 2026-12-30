// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_dfx_engine.hpp"

#include <future>
#include <numbers>
#include <limits>
#include <set>
#include <stdexcept>

namespace kr::dfx {
namespace {

bool copper(Kind k) { return k == Kind::Trace || k == Kind::Copper || k == Kind::Pad || k == Kind::Via; }

bool intersects(Box a, Box b) { return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1; }

Box bounds(const Feature& f) {
    auto box = f.solid.bbox();
    for (const auto& spoke : f.spokes) box.add(spoke.bbox());
    return box;
}

void validate(const Feature& f) {
    auto valid = [](Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); };
    auto solid = [&](const Shape& s) {
        if (!s.holes.empty()) return false;
        if (s.kind == Shape::Kind::Polygon)
            return s.pts.size() >= 3 && std::all_of(s.pts.begin(), s.pts.end(), valid);
        return s.r > 0 && std::isfinite(s.r) && valid(s.a) && valid(s.b);
    };
    if (f.id.empty() || f.layer.empty() || !solid(f.solid) || !(f.height_um >= 0) ||
        !std::isfinite(f.height_um) || (f.kind == Kind::Trace && f.solid.kind != Shape::Kind::Capsule))
        throw std::invalid_argument("Invalid inspection feature");
    for (const auto& s : f.spokes)
        if (s.kind != Shape::Kind::Capsule || !solid(s))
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
void add(Report& out, Defect k, const Feature& a, const std::string& b, Vec2 p, double got, double want) {
    out.push_back({k, a.id, b, a.layer, p.x, p.y, got, want});
}

void angle(Report& out, const Feature& a, const std::string& b, Vec2 p, Vec2 u, Vec2 v, const Rules& r) {
    double deg = std::atan2(std::abs(cross(u, v)), dot(u, v)) * 180 / std::numbers::pi;
    if (deg > 0 && deg < r.min_angle_deg) add(out, Defect::AcidTrap, a, b, p, deg, r.min_angle_deg);
}

void single(Report& out, const Feature& a, const Rules& r) {
    const Shape& s = a.solid;
    if (!copper(a.kind)) return;
    if (s.kind != Shape::Kind::Polygon) {
        if (2 * s.r < r.min_copper_sliver_um)
            add(out, Defect::CopperSliver, a, "", s.a, 2 * s.r, r.min_copper_sliver_um);
        return;
    }
    const auto& pts = s.pts;
    const size_t n = pts.size();
    double area = 0;
    for (size_t i = 0; i < n; ++i) area += cross(pts[i], pts[(i + 1) % n]);
    for (size_t i = 0; i < n; ++i) {
        Vec2 p = pts[i], u = pts[(i + n - 1) % n] - p, v = pts[(i + 1) % n] - p;
        if (cross(u, v) * area > 0) angle(out, a, "", p, u, v, r);
        // A narrow neck must lie inside copper. Skip the two incident edges.
        for (size_t j = 0; j < n; ++j) {
            if (j == i || (j + 1) % n == i) continue;
            auto q = closest(p, pts[j], pts[(j + 1) % n]);
            auto w = norm(p - q);
            if (w > 0 && w < r.min_copper_sliver_um && point_in_shape((p + q) * 0.5, s))
                add(out, Defect::CopperSliver, a, "", (p + q) * 0.5, w, r.min_copper_sliver_um);
        }
    }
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
    if (a.kind == Kind::MaskOpening && b.kind == Kind::MaskOpening) gap(Defect::MaskDam, r.min_mask_dam_um);
    auto land = [](Kind k) { return k == Kind::Pad || k == Kind::Hole || k == Kind::Via; };
    if ((a.kind == Kind::Silk && land(b.kind)) || (b.kind == Kind::Silk && land(a.kind)))
        gap(Defect::SilkOverlap, 0, true);
    auto obstacle = [&](const Feature& f) {
        return f.kind == Kind::Via || (f.kind == Kind::Body && f.height_um > r.tall_body_um);
    };
    if ((a.kind == Kind::Probe && obstacle(b)) || (b.kind == Kind::Probe && obstacle(a)))
        gap(Defect::ProbeClearance, r.probe_margin_um, true);
}

struct Item {
    const Feature* f;
    Box box;
    bool dirty;
};

void thermal(Report& out, const Feature& a, const std::vector<Item>& items, const Rules& r) {
    int count = 0;
    auto box = a.solid.bbox();
    Vec2 center{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
    for (auto& spoke : a.spokes) {
        if (dist_point_shape(spoke.a, a.solid) > kZeroGap || point_in_shape(spoke.b, a.solid)) continue;
        Vec2 pinch = spoke.b;
        auto reach = spoke.bbox().inflated(r.thermal_clearance_um);
        double width = 2 * spoke.r;
        for (const auto& [f, bounds, dirty] : items) {
            if (f->layer != a.layer || !intersects(reach, bounds) ||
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
            add(out, Defect::StarvedThermal, a, "", pinch, width, r.min_thermal_width_um);
    }
    if (count < r.min_thermal_spokes)
        add(out, Defect::StarvedThermal, a, "", center, count, r.min_thermal_spokes);
}
} // namespace

LiveEngine::LiveEngine(Rules rules) : rules_(rules) {
    for (auto v :
         {rules.min_angle_deg, rules.min_copper_sliver_um, rules.min_mask_dam_um, rules.min_thermal_width_um,
          rules.thermal_clearance_um, rules.tall_body_um, rules.probe_margin_um})
        if (!(v >= 0) || !std::isfinite(v)) throw std::invalid_argument("Invalid inspection limit");
    if (rules.min_angle_deg > 180 || rules.min_thermal_spokes < 0)
        throw std::invalid_argument("Invalid inspection rule");
}

const std::vector<Finding>& LiveEngine::refresh(const Transaction& tx, unsigned workers) {
    const auto& r = rules_;
    double halo = std::max(
        {r.min_copper_sliver_um, r.min_mask_dam_um, r.thermal_clearance_um, r.probe_margin_um, kZeroGap});
    std::set<std::string> changed;
    for (auto& id : tx.erase)
        if (id.empty() || !changed.insert(id).second)
            throw std::invalid_argument("Invalid inspection deletion");
    for (auto& f : tx.put) {
        validate(f);
        if (!changed.insert(f.id).second) throw std::invalid_argument("Duplicate inspection edit");
    }
    // Only thermals depend on third parties. Invalidate them even when a
    // blocker leaves the face or is removed from the transaction entirely.
    auto next = scene_;
    std::vector<std::pair<std::string, Box>> dirty;
    for (auto& id : changed) {
        auto old = next.find(id);
        if (old == next.end()) continue;
        dirty.emplace_back(old->second.layer, bounds(old->second).inflated(halo));
        next.erase(old);
    }
    for (auto& f : tx.put) {
        dirty.emplace_back(f.layer, bounds(f).inflated(halo));
        next.emplace(f.id, f);
    }
    std::vector<Item> items;
    std::vector<size_t> work;
    for (auto& [id, f] : next) {
        Box box = bounds(f);
        if (f.kind == Kind::Thermal && !changed.contains(id))
            for (auto& [layer, b] : dirty)
                if (f.layer == layer && intersects(b, box)) {
                    changed.insert(id);
                    break;
                }
        if (changed.contains(id)) work.push_back(items.size());
        items.push_back({&f, box, changed.contains(id)});
    }
    Report result;
    for (auto& f : findings_)
        if (!changed.contains(f.first) && !changed.contains(f.second)) result.push_back(f);
    size_t n = std::min<size_t>(std::clamp(workers, 1u, 64u), work.size());
    auto run = [&](size_t worker) {
        Report out;
        for (size_t k = worker; k < work.size(); k += n) {
            const auto& a = items[work[k]];
            single(out, *a.f, r);
            if (a.f->kind == Kind::Thermal) thermal(out, *a.f, items, r);
            auto reach = a.box.inflated(halo);
            for (size_t j = 0; j < items.size(); ++j) {
                const auto& b = items[j];
                if ((b.dirty && j <= work[k]) || a.f->layer != b.f->layer || !intersects(reach, b.box))
                    continue;
                if (j < work[k])
                    pair_check(out, *b.f, *a.f, r);
                else
                    pair_check(out, *a.f, *b.f, r);
            }
        }
        return out;
    };
    std::vector<std::future<Report>> tasks;
    for (size_t i = 1; i < n; ++i) tasks.push_back(std::async(std::launch::async, run, i));
    auto merge = [&](Report part) { result.insert(result.end(), part.begin(), part.end()); };
    merge(run(0));
    for (auto& task : tasks) merge(task.get());
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    scene_.swap(next);
    findings_.swap(result);
    inspected_ = work.size();
    return findings_;
}

Report full_dfx(const std::vector<Feature>& scene, Rules rules, unsigned workers) {
    return LiveEngine(rules).refresh({scene}, workers);
}
} // namespace kr::dfx
