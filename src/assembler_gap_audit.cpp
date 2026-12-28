// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembler_gap_audit.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

namespace kr {
namespace {

constexpr std::string_view packages[] = {
    "chip_0201", "chip_0402", "chip_0603", "chip_0805", "chip_1206", "chip_1210",
    "soic", "qfn", "bga", "tht",
};

bool known(std::string_view type) {
    return std::ranges::find(packages, type) != std::end(packages);
}

bool named(std::string_view name, std::string_view family) {
    if (!name.starts_with(family)) return false;
    name.remove_prefix(family.size());
    return name.empty() || name.front() == '-' || name.front() == '_';
}

struct Body {
    const PlacementPart& part;
    std::string type;
    Vec2 center;
    Vec2 x, y;  // Unit vectors in the KiCad board frame.
    double hx, hy;
    Vec2 longitudinal;
};

Body make_body(const PlacementPart& part, const std::string& type) {
    const Box& box = part.local_body_um;
    const double angle = std::remainder(part.angle_deg, 360.0) * std::numbers::pi / 180.0;
    const Vec2 x{std::cos(angle), -std::sin(angle)};
    const Vec2 y{-x.y, x.x};
    const Vec2 center = Vec2{part.x_um, part.y_um} + x * ((box.x0 + box.x1) / 2)
                        + y * ((box.y0 + box.y1) / 2);
    const double hx = (box.x1 - box.x0) / 2;
    const double hy = (box.y1 - box.y0) / 2;
    Vec2 axis = hx >= hy ? x : y;
    if (type.starts_with("chip_")) {
        const Vec2 d = part.pads[1].local_position_um - part.pads[0].local_position_um;
        axis = (x * d.x + y * d.y) * (1 / norm(d));
    }
    return {part, type, center, x, y, hx, hy, axis};
}

double radius(const Body& b, Vec2 axis) {
    return b.hx * std::abs(dot(b.x, axis)) + b.hy * std::abs(dot(b.y, axis));
}

struct Gap {
    double um;
    Vec2 direction;
};

Gap measure(const Body& a, const Body& b) {
    // A crossing or contained box may have no vertex on the other's boundary.
    // Use the least penetration axis for contact when there is no positive gap.
    double separation = -std::numeric_limits<double>::infinity();
    Vec2 direction;
    for (Vec2 axis : {a.x, a.y, b.x, b.y}) {
        const double gap = std::abs(dot(a.center - b.center, axis)) - radius(a, axis) - radius(b, axis);
        if (gap > separation) {
            separation = gap;
            direction = axis;
        }
    }
    if (separation <= kZeroGap) return {0, direction};

    // For disjoint rectangles a shortest segment has at least one vertex
    // endpoint. Clamp in the other box's frame, including corner-to-corner.
    Gap best{std::numeric_limits<double>::infinity(), {}};
    auto consider = [&best](const Body& from, const Body& to) {
        for (double u : {-from.hx, from.hx}) {
            for (double v : {-from.hy, from.hy}) {
                const Vec2 p = (from.center - to.center) + from.x * u + from.y * v;
                const Vec2 d = p - to.x * std::clamp(dot(p, to.x), -to.hx, to.hx)
                                 - to.y * std::clamp(dot(p, to.y), -to.hy, to.hy);
                const double distance = norm(d);
                if (distance < best.um) best = {distance, d * (1 / distance)};
            }
        }
    };
    consider(a, b);
    consider(b, a);
    return best;
}

bool use_end(const Body& a, const Body& b, Vec2 direction, const AssemblerGapRule& rule) {
    const bool chip = a.type.starts_with("chip_") || b.type.starts_with("chip_");
    bool side = false, end = false;
    for (const Body* body : {&a, &b}) {
        if (chip && !body->type.starts_with("chip_")) continue;
        const double along = std::abs(dot(direction, body->longitudinal));
        const double across = std::abs(cross(direction, body->longitudinal));
        end |= along >= across - 1e-10;
        side |= across >= along - 1e-10;
    }
    return end && (!side || rule.end_gap_nm > rule.side_gap_nm);
}

using Pair = std::pair<std::string, std::string>;

Pair key(const std::string& a, const std::string& b) {
    return std::minmax(a, b);
}

}  // namespace

std::string assembler_package_type(const PlacementPart& part) {
    std::string name = part.footprint;
    const auto library = name.rfind(':');
    if (library != std::string::npos) name.erase(0, library + 1);
    for (char& c : name) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    const auto& pads = part.pads;
    if (pads.empty()) return "not_assessed";
    if ((named(name, "DIP") || named(name, "THT") || name.ends_with("_THT")
         || name.find("_THT_") != std::string::npos)
        && std::ranges::all_of(pads, [](const PlacementPad& pad) {
            return pad.pad_type == "thru_hole" && pad.drill_um > 0;
        })) return "tht";

    Box centers;
    for (const auto& pad : pads) {
        const Vec2 pos = pad.local_position_um;
        if (pad.pad_type != "smd" || !(pad.size_um.x > 0 && pad.size_um.y > 0)
            || !std::isfinite(pos.x) || !std::isfinite(pos.y)) return "not_assessed";
        centers.add(pos);
    }
    if (pads.size() == 2) {
        const Vec2 delta = pads[1].local_position_um - pads[0].local_position_um;
        if (norm(delta) <= kZeroGap || pads[0].pad_number == pads[1].pad_number) return "not_assessed";
        for (std::string_view prefix : {"R_", "C_", "L_", "CHIP_"}) {
            if (!name.starts_with(prefix)) continue;
            const std::string code = name.substr(prefix.size(), 4);
            if (known("chip_" + code) && named(std::string_view(name).substr(prefix.size()), code))
                return "chip_" + code;
        }
    }
    if (pads.size() < 4 || centers.x0 == centers.x1 || centers.y0 == centers.y1) return "not_assessed";
    if (named(name, "SOIC")) return "soic";
    if (named(name, "QFN") || named(name, "VQFN") || named(name, "WQFN")) return "qfn";
    if ((named(name, "BGA") || named(name, "FBGA") || named(name, "LFBGA"))
        && std::ranges::all_of(pads, [](const PlacementPad& p) { return p.pad_shape == "circle"; }))
        return "bga";
    return "not_assessed";
}

AssemblerGapReport audit_assembler_gaps(const KiCadPcb& pcb, const PlacementBoard& placement,
                                        const AssemblerProfile* profile, const DecouplingPlan* decoupling) {
    AssemblerGapReport report;
    if (!profile) return report;
    if (profile->assembler.empty() || profile->source.page.empty() || profile->source.read_on.empty()
        || profile->measurement_basis != "body_to_body" || profile->pairs.empty())
        throw std::invalid_argument("Assembler audit needs a named, dated body-to-body gap table");

    std::map<Pair, std::size_t> index;
    for (const auto& rule : profile->pairs) {
        if (!known(rule.first_type) || !known(rule.second_type)
            || rule.side_gap_nm < 0 || rule.end_gap_nm < 0
            || !index.emplace(key(rule.first_type, rule.second_type), report.counts.size()).second)
            throw std::invalid_argument("Invalid or duplicate assembler package pair");
        report.counts.push_back({rule});
    }

    std::set<Pair> priority;
    if (decoupling && decoupling->enabled) {
        for (const auto& rule : decoupling->rules) {
            if (rule.pin_class.empty()) priority.insert(key(rule.cap_ref, rule.ic_ref));
        }
    }
    std::set<std::pair<std::size_t, std::string>> dnp;
    for (const auto& fp : pcb.footprints) {
        if (fp.dnp) dnp.emplace(fp.top_level_index, fp.reference);
    }
    std::vector<const PlacementPart*> parts;
    for (const auto& part : placement.parts) {
        if (!dnp.contains({part.top_level_index, part.reference})) parts.push_back(&part);
    }
    std::ranges::sort(parts, [](const auto* a, const auto* b) {
        return std::tie(a->reference, a->top_level_index) < std::tie(b->reference, b->top_level_index);
    });
    std::vector<Body> bodies;
    for (const auto* part : parts) {
        const auto type = assembler_package_type(*part);
        const Box& box = part->local_body_um;
        if (type == "not_assessed") {
            report.not_assessed.push_back({part->reference, part->footprint, "unknown_package"});
        } else if (!(box.x1 > box.x0 && box.y1 > box.y0)
                   || !std::isfinite(box.x1 - box.x0) || !std::isfinite(box.y1 - box.y0)
                   || !std::isfinite(part->x_um) || !std::isfinite(part->y_um)
                   || !std::isfinite(part->angle_deg)) {
            report.not_assessed.push_back({part->reference, part->footprint, "missing_or_invalid_body"});
        } else {
            bodies.push_back(make_body(*part, type));
        }
    }

    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto& a = bodies[i];
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            const auto& b = bodies[j];
            if (a.part.side != b.part.side) continue;
            const auto it = index.find(key(a.type, b.type));
            if (it == index.end()) continue;
            auto& counts = report.counts[it->second];
            ++counts.assessed;
            const Gap gap = measure(a, b);
            const bool end = use_end(a, b, gap.direction, counts.rule);
            const auto limit = end ? counts.rule.end_gap_nm : counts.rule.side_gap_nm;
            if (gap.um + kZeroGap >= static_cast<double>(limit) / 1000.0) continue;
            ++counts.violations;
            report.findings.push_back({a.part.reference, b.part.reference, a.type, b.type,
                                       gap.um * 1000, limit, end ? "end" : "side",
                                       profile->assembler, profile->source,
                                       priority.contains({a.part.reference, b.part.reference})});
        }
    }
    return report;
}

}  // namespace kr
