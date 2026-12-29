// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rigid_flex_folds.hpp"

#include "kr/rigid_flex_audit.hpp"
#include "mech_geometry.hpp"

#include <algorithm>
#include <numeric>
#include <set>
#include <stdexcept>

namespace kr {
namespace {

using namespace mech;
using Owner = std::optional<std::size_t>;
using Solids = std::vector<Solid>;

// The directed line is the start of the arc on the neutral surface.
// The across vector points from the line towards the child in the flat board.
struct Hinge {
    V start, axis, across, centre;
    double radius, target;
};

Hinge hinge(const MechAssembly& assembly, const FoldStep& step, const BendZone& bend) {
    const auto a = bend.axis_start_nm, b = bend.axis_end_nm;
    const V local{a.x/1e6, a.y/1e6, step.neutral_z_nm/1e6};
    const auto start = assembly.orientation.apply(assembly.board.apply(local));
    // Rotate directions without subtracting two translated world coordinates.
    const auto direction = [&](V v) {
        return MechPose{assembly.orientation.degrees,{}}.apply(MechPose{assembly.board.degrees,{}}.apply(v));
    };
    const auto axis = direction(unit({(b.x-a.x)/1e6,(b.y-a.y)/1e6,0}));
    const auto up = direction({0,0,1});
    const double radius = step.radius_nm/1e6;
    return {start, axis, cross(axis,up), start-up*std::copysign(radius,bend.angle_deg),
            radius, bend.angle_deg};
}

struct Motion {
    const Hinge& h;
    double cosine, sine;
    V takeup;

    Motion(const Hinge& hinge, double angle)
        : h(hinge), cosine(std::cos(angle*radians)), sine(std::sin(angle*radians)),
          takeup(h.across*(h.radius*std::abs(angle*radians))) {}

    V rotate(V v) const {
        return v*cosine + cross(h.axis,v)*sine + h.axis*(dot(h.axis,v)*(1-cosine));
    }
    V point(V p) const {
        // The cylindrical arc consumes R * |angle| of the flat neutral surface.
        return h.centre + rotate(p-h.centre-takeup);
    }
    void apply(Solid& s) const {
        for (auto& p : s.points) p = point(p);
        for (auto& face : s.faces) {
            face.normal = rotate(face.normal);
            for (auto& p : face.points) p = point(p);
        }
        for (auto& d : s.directions) d = rotate(d);
    }
    void apply(Hinge& other) const {
        other.start = point(other.start);
        other.centre = point(other.centre);
        other.axis = rotate(other.axis);
        other.across = rotate(other.across);
    }
};

// Differentiate Motion::point with respect to the angle in radians. The
// centre offset cancels the derivative of the arc length. The speed is the
// norm of an affine vector, so its maximum is at an endpoint. A vertex bound
// applies to the entire convex solid, including the closest point as it moves.
double speed_bound(const Hinge& h, const Solid& s) {
    const V arc = h.across*(h.radius*std::abs(h.target*radians));
    double bound = 0;
    for (const auto p : s.points) {
        const auto d = p-h.start;
        bound = std::max({bound, length(cross(h.axis,d)), length(cross(h.axis,d-arc))});
    }
    return bound;
}

struct Sample {
    bool certified = true;
    std::optional<FoldContact> contact;
};

// For a sweep only pairs with one moving solid can change their gap.
// A rigid transform preserves every other pair's distance from the last pose.
Sample inspect(const Solids& solids, const std::vector<Owner>& owners, double angle, double limit,
               const std::vector<double>& speeds = {}, double half_width = 0) {
    Sample sample;
    for (std::size_t i = 0; i < solids.size(); ++i) {
        for (std::size_t j = i+1; j < solids.size(); ++j) {
            if (owners[i] == owners[j]) continue;
            double travel = 0;
            if (!speeds.empty()) {
                if ((speeds[i] < 0) == (speeds[j] < 0)) continue;
                travel = std::max(speeds[i],speeds[j])*half_width*radians;
            }
            V witness;
            const auto gap = clearance(solids[i],solids[j],limit,&witness);
            if (gap.measured <= limit + eps)
                return {false, FoldContact{angle,gap.first,gap.second,gap.measured,witness}};
            if (gap.measured <= limit + eps + travel) sample.certified = false;
        }
    }
    return sample;
}

void sweep(FoldReport& report, const FoldLimits& limits, std::size_t step, const Hinge& h,
           const Solids& start, const std::vector<Owner>& owners, const std::vector<double>& speeds) {
    // Search in travel order. All intervals before 'from' are certified.
    // Keep the earliest known hit even while proving the intervals before it.
    auto hit = report.poses.back();
    std::vector<double> ends{h.target};
    double from = 0;
    while (!ends.empty()) {
        const double to = ends.back();
        if (hit && std::abs(hit->angle_deg-from) <= limits.resolution_deg) {
            report.first = FoldInterval{step,from,hit->angle_deg,hit};
            report.status = FoldStatus::Fail;
            return;
        }
        const double mid = std::midpoint(from,to);
        Solids pose = start;
        const Motion motion(h,mid);
        for (std::size_t i = 0; i < pose.size(); ++i)
            if (speeds[i] >= 0) motion.apply(pose[i]);
        const auto sample = inspect(pose,owners,mid,limits.clearance_mm,speeds,std::abs(to-from)/2);
        if (sample.certified && (!hit || hit->angle_deg != to)) {
            from = to;
            ends.pop_back();
            continue;
        }
        if (report.subdivisions == limits.max_subdivisions || mid == from || mid == to) {
            report.first = FoldInterval{step,from,to,{}};
            report.status = FoldStatus::Unresolved;
            return;
        }
        ++report.subdivisions;
        if (sample.contact) {
            hit = sample.contact;
            ends.clear();
        }
        ends.push_back(mid);
    }
}

FoldReport check(const MechAssembly& assembly, const RigidFlexSpec& spec, const FoldLimits& limits) {
    if (!spec.fold_sequence) throw std::invalid_argument("missing fold sequence");
    const auto& sequence = *spec.fold_sequence;
    std::set<std::string> names;
    std::vector<Owner> owners;
    Solids solids;
    std::vector<bool> pcb(spec.stackup_zones.size());
    for (std::size_t i = 0; i < assembly.bodies.size(); ++i) {
        const auto& body = assembly.bodies[i];
        const auto it = sequence.bodies.find(body.name);
        if (it == sequence.bodies.end() || !names.insert(body.name).second ||
            it->second.has_value() == (body.group == MechGroup::Enclosure))
            throw std::invalid_argument("invalid body attachment: " + body.name);
        auto shape = solid(assembly,i);
        if (!shape) throw std::invalid_argument("incomplete body: " + body.name);
        if (body.group == MechGroup::PCB) pcb[*it->second] = true;
        owners.push_back(it->second);
        solids.push_back(std::move(*shape));
    }
    for (const auto& [name,owner] : sequence.bodies)
        if (!names.contains(name)) throw std::invalid_argument("missing body: " + name);
    const auto require_board = [&](std::size_t region) {
        if (!pcb[region])
            throw std::invalid_argument("missing PCB solid for region " + std::to_string(region));
    };
    require_board(sequence.root_region);
    std::vector<Hinge> hinges;
    std::vector<std::vector<std::size_t>> children(pcb.size());
    for (const auto& step : sequence.steps) {
        require_board(step.child);
        children[step.parent].push_back(step.child);
        hinges.push_back(hinge(assembly,step,spec.bend_zones[step.bend]));
    }
    FoldReport report;
    report.status = FoldStatus::Pass;
    report.poses.push_back(inspect(solids,owners,0,limits.clearance_mm).contact);
    if (report.poses.front()) {
        report.first = FoldInterval{0,0,0,report.poses.front()};
        report.status = FoldStatus::Fail;
    }
    for (std::size_t k = 0; k < hinges.size(); ++k) {
        std::vector<bool> moves(pcb.size());
        std::vector<std::size_t> pending{sequence.steps[k].child};
        while (!pending.empty()) {
            const auto region = pending.back();
            pending.pop_back();
            moves[region] = true;
            for (auto child : children[region]) pending.push_back(child);
        }

        const auto& h = hinges[k];
        const Motion motion(h,h.target);
        Solids end = solids;
        std::vector<double> speeds(solids.size(),-1);
        for (std::size_t i = 0; i < solids.size(); ++i) {
            if (!owners[i] || !moves[*owners[i]]) continue;
            speeds[i] = speed_bound(h,solids[i]);
            motion.apply(end[i]);
        }
        report.poses.push_back(inspect(end,owners,h.target,limits.clearance_mm).contact);
        if (!report.first) sweep(report,limits,k,h,solids,owners,speeds);
        solids = std::move(end);
        for (std::size_t j = k+1; j < hinges.size(); ++j)
            if (moves[sequence.steps[j].parent]) motion.apply(hinges[j]);
    }
    return report;
}

}  // namespace

FoldReport audit_rigid_flex_folds(const MechAssembly& assembly, std::string_view sidecar,
                                 const FoldLimits& limits) {
    try {
        if (!std::isfinite(limits.clearance_mm) || limits.clearance_mm < 0 ||
            !std::isfinite(limits.resolution_deg) || limits.resolution_deg <= 0)
            throw std::invalid_argument("invalid fold limits");
        return check(assembly,parse_rigid_flex(sidecar),limits);
    } catch (const std::invalid_argument& e) {
        FoldReport report;
        report.unknown = e.what();
        return report;
    }
}

}  // namespace kr
