// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembler_gap_audit.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <ranges>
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
    "soic", "qfn", "qfp", "sot", "bga", "tht",
};

bool known(std::string_view type) {
    return std::ranges::find(packages, type) != std::end(packages);
}

bool named(std::string_view name, std::string_view family) {
    if (!name.starts_with(family)) return false;
    name.remove_prefix(family.size());
    return name.empty() || name.front() == '-' || name.front() == '_';
}

bool copper_pad(const PlacementPad& pad) {
    return !pad.has_layer_list || pad.has_copper();
}

// Called only for chips with exactly two copper terminals. Separate paste
// apertures can precede both pads in the footprint.
auto chip_contacts(const PlacementPart& part) {
    return std::pair{std::ranges::find_if(part.pads, copper_pad),
                     std::ranges::find_if(std::views::reverse(part.pads), copper_pad)};
}

struct Body {
    const PlacementPart& part;
    std::string type;
    Vec2 center;
    Vec2 x, y;  // Unit vectors in the KiCad board frame.
    double hx, hy;
    Vec2 longitudinal;
};

// The spacing sketch shows the outer land tips on the lead side and the
// fabrication edge on the other side. Bound both in the footprint frame.
Box package_bounds(const PlacementPart& part) {
    Box box = part.local_body_um;
    const Transform local{rotate({-part.x_um, -part.y_um}, part.angle_deg), part.angle_deg};
    for (const auto& pad : part.pads) {
        if (!copper_pad(pad)) continue;
        if (!pad.copper_bounds_complete) return {};
        if (!pad.copper_shapes_world.empty()) {
            for (const auto& shape : pad.copper_shapes_world) box.add(local.apply(shape).bbox());
        } else {
            // A directly constructed placement may only supply pad dimensions.
            const Vec2 half = pad.size_um * 0.5;
            const Transform pose{pad.local_position_um, part.angle_deg - pad.rotation_deg};
            box.add(pose.apply(Shape::rect(-half.x, -half.y, half.x, half.y)).bbox());
        }
    }
    return box;
}

Body make_body(const PlacementPart& part, const std::string& type, const Box& box) {
    const double angle = std::remainder(part.angle_deg, 360.0) * std::numbers::pi / 180.0;
    const Vec2 x{std::cos(angle), -std::sin(angle)};
    const Vec2 y{-x.y, x.x};
    const Vec2 center = Vec2{part.x_um, part.y_um} + x * ((box.x0 + box.x1) / 2)
                        + y * ((box.y0 + box.y1) / 2);
    const double hx = (box.x1 - box.x0) / 2;
    const double hy = (box.y1 - box.y0) / 2;
    Vec2 axis = hx + kZeroGap >= hy ? x : y;
    if (type.starts_with("chip_")) {
        const auto [first, last] = chip_contacts(part);
        const Vec2 d = last->local_position_um - first->local_position_um;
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

std::optional<AssemblerProfile> lookup_assembler_profile(std::string_view name) {
    if (name != "jlcpcb-smd") return std::nullopt;
    AssemblerProfile profile;
    profile.assembler = "JLCPCB";
    profile.version = "2026-12-29.1";
    profile.effective_date = "2026-09-09";
    profile.source = {"package_gap", "https://jlcpcb.com/help/article/minimum-spacing-for-smd-components",
                      "2026-12-29", "Recommended SMD spacing. Interpretation of the body and land "
                                    "boundary awaits confirmation.", false};
    profile.measurement_basis = "body_and_land_envelope";
    // Upper triangle in page order, converted from the metric column to um.
    constexpr const char* types[] = {"chip_0201", "chip_0402", "chip_0603", "chip_0805", "chip_1206",
                                     "qfn", "qfp", "soic", "sot", "bga"};
    constexpr int gaps_um[] = {
        150, 150, 180, 180, 250, 1000,  500,  400,  200, 1000,
             150, 180, 180, 250, 1000,  500,  400,  200, 1000,
                  180, 180, 250, 1000,  500,  400,  200, 1000,
                       180, 250, 1000,  500,  400,  200, 1000,
                            350, 1000,  500,  400,  200, 1000,
                                 1000, 1000, 1000, 1000, 1500,
                                       1250, 1250, 1000, 1500,
                                              500,  400, 1000,
                                                    400, 1000,
                                                         2000,
    };
    static_assert(std::size(gaps_um) == std::size(types) * (std::size(types) + 1) / 2);
    std::size_t k = 0;
    for (std::size_t i = 0; i < std::size(types); ++i) {
        for (std::size_t j = i; j < std::size(types); ++j) {
            const auto nm = gaps_um[k++] * 1000;
            profile.pairs.push_back({types[i], types[j], nm, nm});
        }
    }
    return profile;
}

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

    // A vendor prefix sometimes precedes an explicit IC family and pin count.
    const auto family = [&name](std::string_view token) {
        if (named(name, token)) return true;
        const auto at = name.find(std::string(token) + "-");
        if (at == std::string::npos || at == 0 || (name[at - 1] != '_' && name[at - 1] != '-')) return false;
        auto count = std::string_view(name).substr(at + token.size() + 1);
        if (count.starts_with("HR-")) count.remove_prefix(3);
        if (count.starts_with('N')) count.remove_prefix(1);
        return !count.empty() && count.front() >= '0' && count.front() <= '9';
    };
    const bool qfn = family("QFN") || family("VQFN") || family("WQFN") || family("HVQFN")
                     || family("TQFN") || family("PVQFN");
    Box centers;
    std::size_t terminals = 0;
    bool round = true;
    for (const auto& pad : pads) {
        // Paste apertures and exposed-pad vias are not package terminals.
        if (!copper_pad(pad)) continue;
        if (qfn && pad.pad_type == "thru_hole" && pad.drill_um > 0) continue;
        ++terminals;
        round &= pad.pad_shape == "circle";
        const Vec2 pos = pad.local_position_um;
        if (pad.pad_type != "smd" || !(pad.size_um.x > 0 && pad.size_um.y > 0)
            || !std::isfinite(pad.size_um.x) || !std::isfinite(pad.size_um.y)
            || !std::isfinite(pad.rotation_deg) || !std::isfinite(pos.x) || !std::isfinite(pos.y)) return "not_assessed";
        centers.add(pos);
    }
    if (terminals == 2 && !qfn) {
        const auto [first, last] = chip_contacts(part);
        const double pitch = norm(last->local_position_um - first->local_position_um);
        if (first->pad_number.empty() || last->pad_number.empty() || first->pad_number == last->pad_number
            || pitch <= kZeroGap || round) return "not_assessed";
        for (std::string_view prefix : {"R_", "C_", "L_", "CHIP_", "LED_", "D_"}) {
            const auto at = name.find(prefix);
            if (at == std::string::npos || (at && name[at - 1] != '-')) continue;
            const auto suffix = std::string_view(name).substr(at + prefix.size());
            const auto code = suffix.substr(0, 4);
            if (!named(suffix, code)) continue;
            // A size code alone cannot turn widely separated terminals into a
            // small chip. Allow for both reflow and extended hand-solder lands.
            constexpr std::pair<std::string_view, int> lengths_um[] = {
                {"0201", 600}, {"0402", 1000}, {"0603", 1600}, {"0805", 2000}, {"1206", 3200}, {"1210", 3200}};
            for (const auto& [size, length] : lengths_um) {
                if (code == size && pitch >= 0.5 * length && pitch <= 1.5 * length) return "chip_" + std::string(code);
            }
        }
    }
    if (terminals < 3 || centers.x0 == centers.x1 || centers.y0 == centers.y1) return "not_assessed";
    // IPC land pattern names put the pitch before P or the ball count before C.
    const auto pattern = [&name](std::string_view prefix, char separator) {
        if (!name.starts_with(prefix)) return false;
        const auto end = name.find_first_not_of("0123456789", prefix.size());
        return end != std::string::npos && end > prefix.size() && name[end] == separator;
    };
    if (round && terminals >= 4 && (family("BGA") || family("FBGA") || family("LFBGA")
                                   || family("CSBGA") || pattern("BGA", 'C')))
        return "bga";
    if (round) return "not_assessed";
    if (family("SOT") || family("TSOT") || named(name, "SOT23") || named(name, "SOT23EBC") || named(name, "SOT89"))
        return "sot";
    if (terminals < 4) return "not_assessed";
    if (named(name, "SOIC") || named(name, "SOP") || pattern("SOIC", 'P') || pattern("SOP", 'P'))
        return "soic";
    if (qfn) return "qfn";
    if (named(name, "QFP") || named(name, "LQFP") || named(name, "TQFP") || named(name, "PQFP"))
        return "qfp";
    return "not_assessed";
}

AssemblerGapReport audit_assembler_gaps(const KiCadPcb& pcb, const PlacementBoard& placement,
                                        const AssemblerProfile* profile, const DecouplingPlan* decoupling) {
    AssemblerGapReport report;
    if (!profile) return report;
    const bool lands = profile->measurement_basis == "body_and_land_envelope";
    if (profile->assembler.empty() || profile->source.page.empty() || profile->source.read_on.empty()
        || (!lands && profile->measurement_basis != "body_to_body") || profile->pairs.empty())
        throw std::invalid_argument("Assembler audit needs a named, dated gap table with a supported boundary");

    std::set<std::string> listed;
    std::map<Pair, std::size_t> index;
    for (const auto& rule : profile->pairs) {
        if (!known(rule.first_type) || !known(rule.second_type)
            || rule.side_gap_nm < 0 || rule.end_gap_nm < 0
            || !index.emplace(key(rule.first_type, rule.second_type), report.counts.size()).second)
            throw std::invalid_argument("Invalid or duplicate assembler package pair");
        listed.insert(rule.first_type);
        listed.insert(rule.second_type);
        report.counts.push_back({rule});
    }

    std::map<Pair, const DecouplingRule*> priority;
    if (decoupling && decoupling->enabled) {
        for (const auto& rule : decoupling->rules) {
            if (rule.pin_class.empty() && rule.limit_um > 0 && std::isfinite(rule.limit_um))
                priority.emplace(key(rule.cap_ref, rule.ic_ref), &rule);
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
        const auto& box = part->local_body_um;
        if (type == "not_assessed") {
            report.not_assessed.push_back({part->reference, part->footprint, "unknown_package"});
        } else if (!listed.contains(type)) {
            ++report.unlisted_packages;
        } else if (!(box.x1 > box.x0 && box.y1 > box.y0)
                   || !std::isfinite(box.x1 - box.x0) || !std::isfinite(box.y1 - box.y0)
                   || !std::isfinite(part->x_um) || !std::isfinite(part->y_um)
                   || !std::isfinite(part->angle_deg)) {
            report.not_assessed.push_back({part->reference, part->footprint, "missing_or_invalid_body"});
        } else {
            const Box bounds = lands ? package_bounds(*part) : box;
            if (bounds.empty()) {
                report.not_assessed.push_back({part->reference, part->footprint, "incomplete_pad_bounds"});
                continue;
            }
            bodies.push_back(make_body(*part, type, bounds));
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
            constexpr std::int64_t near_nm = 2'000'000;
            const double distance_nm = std::round(gap.um * 1000);
            if (!(distance_nm < static_cast<double>(limit) || distance_nm <= near_nm)) continue;
            const auto nm = static_cast<std::int64_t>(distance_nm);
            AssemblerGapFinding record{a.part.reference, b.part.reference, a.type, b.type,
                                       nm, limit, end ? "end" : "side", profile->assembler, profile->source};
            if (nm < limit) {
                ++counts.violations;
                const auto match = priority.find({record.first_ref, record.second_ref});
                if (match != priority.end()) {
                    const auto& rule = *match->second;
                    record.decoupling_conflict = true;
                    record.capacitor = rule.cap_ref;
                    record.supply_pin = rule.pin;
                    record.proximity_limit_nm = std::llround(rule.limit_um * 1000);
                    record.proximity_source = rule.source;
                }
                report.findings.push_back(record);
            }
            if (nm <= near_nm) {
                ++counts.near;
                report.near_pairs.push_back(std::move(record));
            }
        }
    }
    return report;
}

}  // namespace kr
