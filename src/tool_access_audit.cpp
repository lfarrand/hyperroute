// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/tool_access_audit.hpp"

#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {

const char* tool_access_code_name(ToolAccessIssue issue) {
    switch (issue) {
        case ToolAccessIssue::Before: return "tool.before";
        case ToolAccessIssue::Fixed: return "tool.fixed";
        case ToolAccessIssue::Cycle: return "tool.cycle";
        case ToolAccessIssue::Unassessed: return "tool.unassessed";
    }
    throw std::logic_error("Unknown tool access issue");
}

namespace {

using Json = detail::JsonValue;
using Graph = std::map<std::string, std::set<std::string>>;

struct Body {
    std::string id;
    bool fixed = false;
    int left, top, right, bottom, height;
    int x, y, radius, gap, tip;
};

void fields(const Json& obj, std::initializer_list<std::string_view> names) {
    if (obj.kind != Json::Kind::Object) throw std::invalid_argument("Expected a tool access object");
    for (const auto& [key, value] : obj.obj_val)
        if (std::find(names.begin(), names.end(), key) == names.end())
            throw std::invalid_argument("Unknown tool access field " + key);
}

bool dimension(const Json& j, int& out, int minimum = 0) {
    // Limit the span so both squared distance terms fit in int64_t.
    if (j.kind != Json::Kind::Number || j.num_val < minimum || j.num_val > 100000000 ||
        j.num_val != std::trunc(j.num_val)) return false;
    out = static_cast<int>(j.num_val);
    return true;
}

bool point(const std::vector<Json>& a, std::size_t offset, int& x, int& y) {
    return dimension(a[offset], x, -100000000) && dimension(a[offset + 1], y, -100000000);
}

bool read_body(Json& j, Body& b) {
    fields(j, {"outline_um", "height_um", "fixed", "pickup_um", "radius_um", "gap_um", "tip_um"});
    auto& data = j.obj_val;
    if (data.contains("fixed")) {
        const auto& fixed = data.at("fixed");
        if (fixed.kind != Json::Kind::Bool) throw std::invalid_argument("Expected a Boolean fixed flag");
        b.fixed = fixed.bool_val;
    }
    const auto& box = data["outline_um"].arr_val;
    if (box.size() != 4 || !point(box, 0, b.left, b.top) || !point(box, 2, b.right, b.bottom) ||
        b.left >= b.right || b.top >= b.bottom || !dimension(data["height_um"], b.height, 1)) return false;
    if (b.fixed) return true;
    const auto& p = data["pickup_um"].arr_val;
    return p.size() == 2 && point(p, 0, b.x, b.y) && dimension(data["radius_um"], b.radius, 1) &&
           dimension(data["gap_um"], b.gap) && dimension(data["tip_um"], b.tip);
}

// The swept cylinder extends from the tip to infinity on the outward axis.
// Contact at the specified gap passes. Compare squares before any rounding.
std::optional<double> obstruction(const Body& a, const Body& b) {
    const int vertical = a.tip - b.height;
    if (vertical >= a.gap) return std::nullopt;
    const std::int64_t dx = std::max({b.left - a.x, 0, a.x - b.right});
    const std::int64_t dy = std::max({b.top - a.y, 0, a.y - b.bottom});
    const std::int64_t limit = a.radius + a.gap;
    const auto square = dx * dx + dy * dy;
    if (square >= limit * limit) return std::nullopt;
    // Inside the rectangle, include the distance to the nearest edge.
    const double radial = square ? std::sqrt(static_cast<double>(square)) - a.radius
        : -a.radius - std::min({a.x - b.left, b.right - a.x, a.y - b.top, b.bottom - a.y});
    return std::max(radial, static_cast<double>(vertical));
}

// Every vertex left by Kahn has a remaining predecessor. Follow one until
// it repeats, then reverse just the loop to give the actual edge direction.
std::vector<std::string> find_cycle(const Graph& incoming) {
    std::vector<std::string> path;
    std::map<std::string, std::size_t> seen;
    auto ref = incoming.begin()->first;
    while (seen.emplace(ref, path.size()).second) {
        path.push_back(ref);
        ref = *incoming.at(ref).begin();
    }
    path.erase(path.begin(), path.begin() + seen.at(ref));
    path.push_back(ref);
    std::reverse(path.begin(), path.end());
    return path;
}

}  // namespace

ToolAccessReport audit_tool_access(const AssemblyVariantReport& assembly, std::string_view config_json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(config_json).parse(root, error))
        throw std::invalid_argument("Invalid tool access JSON. " + error);
    fields(root, {"side", "parts", "obstacles", "before"});
    ToolAccessReport report;
    report.side = root.obj_val["side"].str_val;
    if (report.side != "front" && report.side != "back")
        throw std::invalid_argument("Select front or back for tool access");
    const auto layer = report.side == "front" ? "F.Cu" : "B.Cu";
    auto& parts = root.obj_val["parts"];
    auto& obstacles = root.obj_val["obstacles"];
    auto& before = root.obj_val["before"];
    if ((parts.kind != Json::Kind::Null && parts.kind != Json::Kind::Object) ||
        (obstacles.kind != Json::Kind::Null && obstacles.kind != Json::Kind::Object) ||
        (before.kind != Json::Kind::Null && before.kind != Json::Kind::Array))
        throw std::invalid_argument("Expected part and obstacle maps and an array of order constraints");

    std::map<std::string, Body> bodies;
    std::set<std::string> known, missing;
    for (const auto& p : assembly.parts) {
        known.insert(p.reference);
        if (p.dnp) continue;
        if (p.layer != "F.Cu" && p.layer != "B.Cu") missing.insert(p.reference);
        if (p.layer != layer) continue;
        if (p.reference.empty() || bodies.contains(p.reference)) {
            missing.insert(p.reference);
            continue;
        }
        auto& b = bodies[p.reference];
        b.id = p.object_id;
        auto& data = parts.obj_val[p.reference];
        if (data.kind == Json::Kind::Null || !read_body(data, b)) missing.insert(p.reference);
    }
    for (const auto& [ref, data] : parts.obj_val)
        if (!known.contains(ref)) missing.insert(ref);
    for (auto& [ref, data] : obstacles.obj_val) {
        fields(data, {"outline_um", "height_um"});
        auto& b = bodies[ref];
        b.fixed = true;
        if (ref.empty() || known.contains(ref) || !read_body(data, b)) missing.insert(ref);
    }
    if (!missing.empty()) {
        report.status = "unassessed";
        for (const auto& ref : missing)
            report.findings.push_back({ToolAccessIssue::Unassessed, ref, {}, std::nullopt});
        return report;
    }

    Graph incoming, outgoing;
    std::set<std::string> installed;
    for (const auto& [ref, b] : bodies) {
        if (b.fixed) installed.insert(ref);
        else incoming.try_emplace(ref);
    }
    auto edge = [&](const std::string& a, const std::string& b) {
        incoming.at(b).insert(a);
        outgoing[a].insert(b);
    };
    for (const auto& pair : before.arr_val) {
        const auto& refs = pair.arr_val;
        if (refs.size() != 2 || !incoming.contains(refs[0].str_val) || !incoming.contains(refs[1].str_val))
            throw std::invalid_argument("Each order pair needs two installation references on this side");
        edge(refs[0].str_val, refs[1].str_val);
    }

    bool blocked = false;
    for (const auto& [ref, a] : bodies) {
        if (a.fixed) continue;
        for (const auto& [other, b] : bodies) {
            if (ref == other) continue;
            const auto gap = obstruction(a, b);
            if (!gap) continue;
            report.findings.push_back({b.fixed ? ToolAccessIssue::Fixed : ToolAccessIssue::Before,
                                       ref, other, gap, a.gap});
            if (b.fixed) blocked = true;
            else edge(ref, other);
        }
    }

    std::set<std::pair<std::string, std::string>> ready;
    for (const auto& [ref, deps] : incoming)
        if (deps.empty()) ready.emplace(bodies.at(ref).id, ref);
    std::vector<std::string> order;
    while (!ready.empty()) {
        const auto ref = ready.begin()->second;
        ready.erase(ready.begin());
        order.push_back(ref);
        incoming.erase(ref);
        for (const auto& next : outgoing[ref]) {
            auto& deps = incoming.at(next);
            deps.erase(ref);
            if (deps.empty()) ready.emplace(bodies.at(next).id, next);
        }
    }
    if (!incoming.empty()) {
        report.cycle = find_cycle(incoming);
        report.findings.push_back({ToolAccessIssue::Cycle, report.cycle.front(), {}, std::nullopt});
        blocked = true;
    }
    report.status = blocked ? "blocked" : "clear";
    if (blocked) return report;

    // Replay against the actual installed set before publishing any step.
    for (const auto& ref : order) {
        for (const auto& other : installed)
            if (obstruction(bodies.at(ref), bodies.at(other)))
                throw std::logic_error("Tool access replay failed for " + ref + " at " + other);
        installed.insert(ref);
    }
    report.order = std::move(order);
    return report;
}

}  // namespace kr
