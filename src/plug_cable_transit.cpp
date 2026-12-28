// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/plug_cable_transit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace kr {
namespace {

using V = MechPoint;
constexpr double eps = 1e-9; // Same closure tolerance (mm) as the STEP audit.
constexpr double inf = std::numeric_limits<double>::infinity();

V operator+(V a, V b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
V operator-(V a, V b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
V operator*(V a, double k) { return {a.x*k, a.y*k, a.z*k}; }
double dot(V a, V b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
V cross(V a, V b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
double norm(V a) { return std::sqrt(dot(a,a)); }
V unit(V a) { return a*(1/norm(a)); }
bool valid(V p) { return norm(p) < 1e9; }

V board_point(const MechAssembly& a, V p) { return a.orientation.apply(a.board.apply(p)); }

MountResult alignment(const MechAssembly& a, const MountAxes& m) {
    const V hole = board_point(a,m.hole.origin);
    const V boss = a.orientation.apply(a.enclosure.apply(m.boss.origin));
    const MechPose rotation{a.orientation.degrees,{}};
    const V h = rotation.apply(MechPose{a.board.degrees,{}}.apply(m.hole.direction));
    const V b = rotation.apply(MechPose{a.enclosure.degrees,{}}.apply(m.boss.direction));
    if (!valid(hole) || !valid(boss) || !valid(h) || !valid(b) || norm(h) < eps || norm(b) < eps ||
        !std::isfinite(m.tolerance_mm) || m.tolerance_mm < 0) return {};
    const double offset = norm(cross(boss-hole,unit(h)));
    const bool parallel = norm(cross(unit(h),unit(b))) <= 1e-12;
    const bool fits = parallel && offset <= m.tolerance_mm + eps;
    return {fits ? MechStatus::Pass : MechStatus::Fail,offset,parallel};
}

struct Face {
    MechFace id;
    V normal;
    std::vector<V> points;
    V next(std::size_t i) const { return points[(i+1)%points.size()]; }
    double height(V p) const { return dot(normal,p-points.front()); }
};
using Solid = std::vector<Face>;

// The existing STEP audit has already checked closure, convexity and winding.
Solid solid(const MechAssembly& a, std::size_t body) {
    Solid result;
    for (const auto& loop : a.bodies[body].faces) {
        Face f{{body,result.size()},{},{}};
        for (auto i : loop) f.points.push_back(a.position(body,a.bodies[body].vertices[i]));
        f.normal = unit(cross(f.points[1]-f.points[0],f.points.back()-f.points[0]));
        result.push_back(std::move(f));
    }
    return result;
}

struct Station {
    V point, tangent;
    double distance;
};

// Rational quadratic in power form. The positive denominator lets us solve
// contact equations as polynomials, without a chord or time-step tolerance.
struct Span {
    V start, end;
    std::optional<V> center;
    double length;
    V linear, quadratic;
    double weight; // Denominator = 1 + weight*u*(1-u).

    V point(double u) const {
        return start + (linear + quadratic*u)*(u/(1+weight*u*(1-u)));
    }
    V tangent(V p) const {
        if (!center) return unit(end-start);
        return unit(cross(cross(start-*center,end-*center),p-*center));
    }
    Station at(double u) const {
        const V p = point(u);
        double d = length*u;
        if (center) {
            const V a = start-*center, b = p-*center;
            d = norm(a)*std::atan2(norm(cross(a,b)),dot(a,b));
        }
        return {p,tangent(p),d};
    }
};

using Path = std::vector<Span>;
bool append(Path& path, V a, V b, std::optional<V> center = {}) {
    if (!valid(a) || !valid(b) || norm(b-a) < eps) return false;
    Span span{a,b,center,norm(b-a),b-a,{},0};
    if (center) {
        const V r = a-*center, s = b-*center;
        if (!valid(*center) || norm(r) < eps || norm(s) < eps || std::abs(norm(r)-norm(s)) > eps ||
            norm(cross(unit(r),unit(s))) < 1e-12) return false;
        const double angle = std::atan2(norm(cross(r,s)),dot(r,s));
        span.length = norm(r)*angle;
        span.weight = 2*(std::cos(angle/2)-1);
        span.linear = span.tangent(a)*(2*norm(r)*std::sin(angle/2));
        span.quadratic = b-a-span.linear;
    }
    path.push_back(span);
    return true;
}

double path_length(const Path& path) {
    double length = 0;
    for (const auto& span : path) length += span.length;
    return length;
}

// Intersect the times of overlap on every separating axis. Face normals
// alone miss skew edges. The interval can close before the plug seats.
std::optional<double> plug_entry(const Solid& plug, const Solid& obstacle, V motion) {
    double enter = 0, leave = 1;
    auto range = [](const Solid& body, V n) {
        double lo = inf, hi = -inf;
        for (const auto& f : body)
            for (V p : f.points) {
                lo = std::min(lo,dot(p,n));
                hi = std::max(hi,dot(p,n));
            }
        return std::pair{lo,hi};
    };
    auto overlaps = [&](V n) {
        const auto [a,b] = range(plug,n);
        const auto [c,d] = range(obstacle,n);
        const double speed = dot(n,motion);
        if (std::abs(speed) < eps) return b >= c-eps && a <= d+eps;
        const double t = (c-b)/speed, u = (d-a)/speed;
        enter = std::max(enter,std::min(t,u));
        leave = std::min(leave,std::max(t,u));
        return enter <= leave + 1e-13;
    };
    for (const auto& f : plug) if (!overlaps(f.normal)) return {};
    for (const auto& g : obstacle) if (!overlaps(g.normal)) return {};
    for (const auto& f : plug)
        for (std::size_t i = 0; i < f.points.size(); ++i)
            for (const auto& g : obstacle)
                for (std::size_t j = 0; j < g.points.size(); ++j) {
                    const V n = cross(unit(f.next(i)-f.points[i]),unit(g.next(j)-g.points[j]));
                    if (norm(n) > 1e-13 && !overlaps(unit(n))) return {};
                }
    return std::min(enter,1.);
}

// Clip a face to the other solid. At first contact the resulting vertices
// lie on both shells, even for an edge crossing the interior of a face.
std::vector<V> clip(std::vector<V> polygon, const Solid& body) {
    for (const auto& plane : body) {
        if (polygon.empty()) break;
        std::vector<V> out;
        V a = polygon.back();
        for (V b : polygon) {
            const double x = plane.height(a), y = plane.height(b);
            if ((x > eps) != (y > eps))
                out.push_back(a+(b-a)*std::clamp(x/(x-y),0.,1.));
            if (y <= eps) out.push_back(b);
            a = b;
        }
        polygon = std::move(out);
    }
    return polygon;
}

TransitContact plug_contact(const Solid& plug, const Solid& obstacle, TransitPosition at, V direction) {
    TransitContact hit{at,{},std::nullopt,{}};
    double best = inf, facing = -inf;
    auto inspect = [&](const Solid& left, const Solid& right, bool reverse) {
        for (const auto& f : left)
            for (V p : clip(f.points,right))
                for (const auto& g : right) {
                    const double gap = std::abs(g.height(p));
                    const double score = dot(f.normal-g.normal,direction)*(reverse ? -1 : 1);
                    if (gap < best-eps || (std::abs(gap-best) <= eps && score > facing)) {
                        best = gap;
                        facing = score;
                        hit = {at,reverse ? f.id : g.id,reverse ? g.id : f.id,p};
                    }
                }
    };
    inspect(plug,obstacle,false);
    // The plug can already surround the obstacle at the start of travel.
    if (best > eps) inspect(obstacle,plug,true);
    return hit;
}

using Polynomial = std::array<double,5>;

// Derivative roots divide [0,1] into monotone intervals. Retain the extrema
// too, so that a tangent (double root) reaches the geometric distance check.
std::vector<double> candidates(Polynomial p, int degree) {
    while (degree && p[degree] == 0) --degree;
    if (!degree) return {0,1};
    Polynomial derivative{};
    for (int i = 1; i <= degree; ++i) derivative[i-1] = i*p[i];
    auto cuts = candidates(derivative,degree-1);
    auto value = [&](double u) {
        double y = p[degree];
        for (int i = degree-1; i >= 0; --i) y = y*u+p[i];
        return y;
    };
    std::vector<double> result{0};
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        double a = cuts[i-1], b = cuts[i];
        const bool negative = value(a) < 0;
        if (negative != (value(b) < 0)) {
            for (int step = 0; step < 60; ++step) {
                const double mid = std::midpoint(a,b);
                if ((value(mid) < 0) == negative) a = mid;
                else b = mid;
            }
            result.push_back(std::midpoint(a,b));
        }
        result.push_back(cuts[i]);
    }
    return result;
}

struct CableHit {
    double u = inf;
    MechFace face{};
    V witness;
};

// The offset of a convex solid consists of planar faces, round edge strips
// and spherical corners. Solve each support feature and check its finite extent.
CableHit cable_entry(const Span& span, double radius, const Solid& body) {
    CableHit hit;
    const auto closest = std::max_element(body.begin(),body.end(),[&](const Face& a, const Face& b) {
        return a.height(span.start) < b.height(span.start);
    });
    if (closest->height(span.start) <= 0)
        return {0,closest->id,span.start-closest->normal*closest->height(span.start)};

    const std::array<double,3> den{1,span.weight,-span.weight};
    for (const auto& face : body) {
        const double offset = face.height(span.start)-radius;
        Polynomial plane{offset,offset*den[1]+dot(span.linear,face.normal),
                         offset*den[2]+dot(span.quadratic,face.normal)};
        for (double u : candidates(plane,2)) {
            if (u >= hit.u) break;
            const V p = span.point(u);
            const double h = face.height(p);
            if (std::abs(h) > radius+eps) continue;
            bool inside = true;
            for (std::size_t i = 0; i < face.points.size(); ++i) {
                const V a = face.points[i], edge = unit(face.next(i)-a);
                if (dot(cross(edge,p-a),face.normal) < -eps) inside = false;
            }
            if (inside) hit = {u,face.id,p-face.normal*h};
        }
        for (std::size_t i = 0; i < face.points.size(); ++i) {
            const V a = face.points[i], edge = face.next(i)-a;
            for (V axis : {unit(edge),V{}}) { // A zero axis selects the vertex.
                const V delta = span.start-a;
                std::array<V,3> q{delta,span.linear+delta*den[1],span.quadratic+delta*den[2]};
                for (auto& v : q) v = v-axis*dot(v,axis);
                Polynomial distance{};
                for (std::size_t j = 0; j < q.size(); ++j)
                    for (std::size_t k = 0; k < q.size(); ++k)
                        distance[j+k] += dot(q[j],q[k])-radius*radius*den[j]*den[k];
                for (double u : candidates(distance,4)) {
                    if (u >= hit.u) break;
                    const V p = span.point(u);
                    const V nearest = a+axis*std::clamp(dot(p-a,axis),0.,norm(edge));
                    if (norm(p-nearest) <= radius+eps) hit = {u,face.id,nearest};
                }
            }
        }
    }
    return hit;
}

TransitSection section(TransitPosition at, V tangent, V marker, double radius) {
    const V delta = marker-at.point;
    V perpendicular = delta-tangent*dot(tangent,delta);
    if (norm(perpendicular) < eps) {
        const V axis = std::abs(tangent.z) < 0.9 ? V{0,0,1} : V{0,1,0};
        perpendicular = axis-tangent*dot(tangent,axis);
    }
    const V up = unit(perpendicular);
    return {at,tangent,up,{dot(delta,tangent),dot(delta,up)},{},{},radius,{}};
}

std::vector<TransitSection::XY> outline(const Solid& solid, const TransitSection& view) {
    using XY = TransitSection::XY;
    const V n = cross(view.horizontal,view.vertical);
    std::vector<XY> points;
    XY center{};
    auto add = [&](V p) {
        XY xy{dot(p,view.horizontal),dot(p,view.vertical)};
        for (auto q : points)
            if (std::hypot(q[0]-xy[0],q[1]-xy[1]) < eps) return;
        points.push_back(xy);
        center[0] += xy[0];
        center[1] += xy[1];
    };
    for (const auto& f : solid)
        for (std::size_t i = 0; i < f.points.size(); ++i) {
            const V a = f.points[i]-view.at.point, b = f.next(i)-view.at.point;
            const double x = dot(a,n), y = dot(b,n);
            if (std::abs(x) <= eps) add(a);
            if ((x < 0) != (y < 0)) add(a+(b-a)*(x/(x-y)));
        }
    if (points.empty()) return points;
    for (auto& x : center) x /= static_cast<double>(points.size());
    auto angle = [&](XY p) { return std::atan2(p[1]-center[1],p[0]-center[0]); };
    std::stable_sort(points.begin(),points.end(),[&](XY a, XY b) { return angle(a) < angle(b); });
    return points;
}

void translate(Solid& body, V delta) {
    for (auto& f : body)
        for (auto& p : f.points) p = p+delta;
}

void sweep(TransitReport& report, const Path& path, const std::vector<Solid>& obstacles,
           const Solid& plug, V origin, double radius) {
    const bool insertion = !plug.empty();
    auto& contacts = insertion ? report.plug_hits : report.cable_hits;
    const double total = path_length(path);
    double distance = 0;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto& span = path[i];
        Solid moving = plug;
        translate(moving,span.start-origin);
        for (const auto& obstacle : obstacles) {
            auto position = [&](Station s) {
                const double d = distance+s.distance;
                return TransitPosition{i,d/total,d,s.point};
            };
            if (insertion) {
                const auto u = plug_entry(moving,obstacle,span.end-span.start);
                if (!u) continue;
                auto touching = moving;
                const auto station = span.at(*u);
                translate(touching,station.point-span.start);
                auto hit = plug_contact(touching,obstacle,position(station),station.tangent);
                if (!hit.plug) {
                    report.insertion = MechStatus::Unknown;
                    continue;
                }
                contacts.push_back(hit);
            } else {
                const auto hit = cable_entry(span,radius,obstacle);
                if (hit.u <= 1)
                    contacts.push_back({position(span.at(hit.u)),hit.face,{},hit.witness});
            }
        }
        distance += span.length;
    }
    std::stable_sort(contacts.begin(),contacts.end(),[](const auto& a, const auto& b) {
        return a.at.distance_mm < b.at.distance_mm;
    });
    if (contacts.empty()) return;
    if (insertion) report.insertion = MechStatus::Fail;
    else report.clearance = MechStatus::Fail;
    if (report.section) return;
    const auto& hit = contacts.front();
    auto& view = report.section.emplace(section(hit.at,path[hit.at.span].tangent(hit.at.point),hit.witness,radius));
    for (const auto& body : obstacles)
        if (body.front().id.body == hit.obstacle.body) view.obstacle = outline(body,view);
    if (insertion) {
        auto body = plug;
        translate(body,hit.at.point-origin);
        view.plug = outline(body,view);
    }
}

void check_bends(TransitReport& report, const Path& path, const PlugCableTransit& spec) {
    const bool rated = spec.min_bend_mm && std::isfinite(*spec.min_bend_mm) && *spec.min_bend_mm > 0;
    if (rated) report.bends = MechStatus::Pass;
    const double total = path_length(path);
    double distance = 0;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto& span = path[i];
        const V tangent = span.tangent(span.start);
        auto record = [&](double radius) {
            MechStatus status = MechStatus::Unknown;
            if (rated) {
                status = radius < *spec.min_bend_mm ? MechStatus::Fail : MechStatus::Pass;
                if (status == MechStatus::Fail) report.bends = status;
            }
            CableBend bend{{i,distance/total,distance,span.start},radius,status};
            report.radii.push_back(bend);
            if (!report.tightest || radius < report.tightest->radius_mm) report.tightest = bend;
        };
        if (i && norm(tangent-path[i-1].tangent(path[i-1].end)) > 1e-10) record(0);
        // A rigid pose cannot change a bend radius. Compare the drawing
        // dimensions before rotation and translation round the coordinates.
        if (span.center) {
            const V start = i ? spec.cable[i-1].end : *spec.cable_start;
            record(norm(start-*spec.cable[i].center));
        }
        distance += span.length;
    }
    if (!report.section && report.tightest && spec.cable_radius_mm > 0 && std::isfinite(spec.cable_radius_mm)) {
        const auto& bend = *report.tightest;
        const auto& span = path[bend.at.span];
        const auto i = bend.at.span;
        const V marker = bend.radius_mm == 0 ? span.start-path[i-1].tangent(span.start) : *span.center;
        auto view = section(bend.at,span.tangent(span.start),marker,spec.cable_radius_mm);
        if (bend.radius_mm == 0) {
            view.marker = {};
        } else {
            const V d = span.end-span.start;
            view.bend_end = TransitSection::XY{dot(d,view.horizontal),dot(d,view.vertical)};
        }
        report.section = std::move(view);
    }
}

MechStatus combine(MechStatus a, MechStatus b) {
    if (a == MechStatus::Unknown || b == MechStatus::Unknown) return MechStatus::Unknown;
    return a == MechStatus::Fail || b == MechStatus::Fail ? MechStatus::Fail : MechStatus::Pass;
}

}  // namespace

TransitReport audit_plug_cable(const MechAssembly& a, const PlugCableTransit& spec) {
    TransitReport report;
    if (!spec.mounts.empty()) report.alignment = MechStatus::Pass;
    for (const auto& pair : spec.mounts) {
        const auto result = spec.case_datum_known ? alignment(a,pair) : MountResult{};
        report.mounts.push_back(result);
        report.alignment = combine(report.alignment,result.status);
    }

    // Only the shell validation is relevant here. Print limits and static
    // board clearances cannot establish transit clearance.
    report.unknown_bodies = audit_mech(a,{0,1,90,{0,0,1},{}}).unknown_bodies;
    auto known = [&](std::size_t i) {
        return i < a.bodies.size() && !std::binary_search(report.unknown_bodies.begin(),report.unknown_bodies.end(),i);
    };
    std::vector<Solid> obstacles;
    if (spec.case_datum_known)
        for (std::size_t i = 0; i < a.bodies.size(); ++i)
            if (known(i) && a.bodies[i].group == MechGroup::Enclosure) obstacles.push_back(solid(a,i));

    if (!obstacles.empty() && spec.plug_body && known(*spec.plug_body) &&
        a.bodies[*spec.plug_body].group != MechGroup::Enclosure && spec.insertion.size() >= 2) {
        Path path;
        for (std::size_t i = 1; i < spec.insertion.size(); ++i)
            if (!append(path,board_point(a,spec.insertion[i-1]),board_point(a,spec.insertion[i]))) break;
        if (path.size()+1 == spec.insertion.size()) {
            report.insertion = MechStatus::Pass;
            sweep(report,path,obstacles,solid(a,*spec.plug_body),a.position(*spec.plug_body,{}),0);
        }
    }

    if (spec.cable_start && !spec.cable.empty()) {
        Path path;
        V start = board_point(a,*spec.cable_start);
        for (const auto& input : spec.cable) {
            const V end = board_point(a,input.end);
            std::optional<V> center;
            if (input.center) center = board_point(a,*input.center);
            if (!append(path,start,end,center)) break;
            start = end;
        }
        if (path.size() == spec.cable.size()) {
            if (!obstacles.empty() && spec.cable_radius_mm > 0 && std::isfinite(spec.cable_radius_mm)) {
                report.clearance = MechStatus::Pass;
                sweep(report,path,obstacles,{}, {},spec.cable_radius_mm);
            }
            check_bends(report,path,spec);
        }
    }
    if (!report.unknown_bodies.empty()) {
        if (report.insertion == MechStatus::Pass) report.insertion = MechStatus::Unknown;
        if (report.clearance == MechStatus::Pass) report.clearance = MechStatus::Unknown;
    } else {
        report.status = combine(combine(report.alignment,report.insertion),combine(report.clearance,report.bends));
    }
    return report;
}

}  // namespace kr
