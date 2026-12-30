// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_spatial_overlay.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace kr::gui_ai {
namespace {
using exact::Point;
using exact::Crossing;
using Polygon = std::vector<Point>;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid spatial selection or scene");
}

// Leave room for exact half-grid midpoints at concave boundary contacts.
Point twice(Point p) {
    constexpr auto limit = std::numeric_limits<std::int64_t>::max() / 2;
    require(p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit);
    return {p.x * 2, p.y * 2};
}

Polygon polygon(const Lasso& pick) {
    require(pick.hops <= 2 && (!pick.depth_nm || pick.depth_nm->first <= pick.depth_nm->second));
    Polygon p = pick.outline;
    if (p.size() == 2) {
        const auto a = p.front(), b = p.back();
        p = {a, {b.x, a.y}, b, {a.x, b.y}};
    }
    const auto n = p.size();
    require(n >= 3);
    for (std::size_t i = 0; i < n; ++i) {
        twice(p[i]);
        const auto next = (i + 1) % n;
        require(p[i] != p[next]);
        for (auto j = i + 1; j < n; ++j) {
            const auto end = (j + 1) % n;
            const bool adjacent = next == j || end == i;
            require(crossing(p[i], p[next], p[j], p[end]) ==
                    (adjacent ? Crossing::Touch : Crossing::Apart));
        }
    }
    return p;
}

bool inside(const Polygon& p, Point q) {
    bool odd = false;
    auto a = p.back();
    for (auto b : p) {
        const int side = orientation(a, b, q);
        if (!side && std::min(a.x, b.x) <= q.x && q.x <= std::max(a.x, b.x) &&
            std::min(a.y, b.y) <= q.y && q.y <= std::max(a.y, b.y)) return true;
        if ((a.y > q.y) != (b.y > q.y) && (side > 0) == (b.y > a.y)) odd = !odd;
        a = b;
    }
    return odd;
}

bool enclosed(const Polygon& p, const Lasso& pick, const SpatialObject& obj) {
    auto contains = [&](SpatialPoint pt) {
        return (!pick.depth_nm || (pt.z_nm >= pick.depth_nm->first && pt.z_nm <= pick.depth_nm->second)) &&
               inside(p, pt.xy);
    };
    if (!obj.anchor || !contains(*obj.anchor)) return false;
    if (!obj.end) return true;
    if (!contains(*obj.end)) return false;
    // After excluding proper crossings, membership can change only at
    // polygon vertices. Test each interval, including boundary overlaps.
    const auto a = obj.anchor->xy, b = obj.end->xy;
    Polygon cuts{a, b}, scaled;
    auto prev = p.back();
    for (auto v : p) {
        if (crossing(a, b, prev, v) == Crossing::Cross) return false;
        if (crossing(a, b, v, v) == Crossing::Touch) cuts.push_back(v);
        scaled.push_back(twice(v));
        prev = v;
    }
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        const auto u = cuts[i - 1], v = cuts[i];
        if (!inside(scaled, {u.x + v.x, u.y + v.y})) return false;
    }
    return true;
}

bool present(std::string_view s) {
    return s.find_first_not_of(" \r\n\t") != s.npos &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

std::string quote(std::string_view s) {
    require(present(s));
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::string point(SpatialPoint p) {
    return std::string("[") + std::to_string(p.xy.x) + "," + std::to_string(p.xy.y) + "," +
           std::to_string(p.z_nm) + "]";
}

constexpr std::array pin_roles{"power", "ground", "input", "output", "bidirectional", "passive", "NC", "unknown"};
constexpr std::array kinds{"component", "net", "return_plane", "copper"};
using Graph = std::map<SpatialKey, std::vector<SpatialKey>>;

std::string row(const SpatialKey& key, const SpatialObject& obj, unsigned hop,
                const std::vector<SpatialKey>& edges, const MicroSnapshot& packed) {
    std::string out = "{\"kind\":" + quote(kinds[static_cast<unsigned>(key.kind)]) +
                      ",\"id\":" + quote(key.id) + ",\"hop\":" + std::to_string(hop);
    if (obj.anchor) out += ",\"at_nm\":" + point(*obj.anchor);
    if (obj.end) out += ",\"end_nm\":" + point(*obj.end);
    // Emit each edge once, only once both endpoints are in the budget.
    std::string links;
    for (const auto& neighbor : edges) {
        if (!packed.distance.contains(neighbor)) continue;
        if (!links.empty()) links += ',';
        links += "[" + quote(kinds[static_cast<unsigned>(neighbor.kind)]) + "," + quote(neighbor.id) + "]";
    }
    if (!links.empty()) out += ",\"links\":[" + links + "]";
    if (!obj.pins.empty()) {
        std::vector<std::string> pins;
        for (const auto& pin : obj.pins) {
            const auto role = static_cast<unsigned>(pin.role);
            require(role < pin_roles.size() && pin.page > 0);
            pins.push_back("[" + quote(pin.number) + "," + quote(pin.name) + "," +
                           quote(pin_roles[role]) + "," + std::to_string(pin.page) + "]");
        }
        std::sort(pins.begin(), pins.end());
        out += ",\"pins\":[";
        for (const auto& pin : pins) {
            if (out.back() != '[') out += ',';
            out += pin;
        }
        out += ']';
    }
    return out + "}\n";
}

std::string milli(std::int64_t value) {
    std::string s = std::to_string(value / 1000);
    if (value % 1000) {
        s += '.';
        s += std::to_string(1000 + value % 1000).substr(1);
        while (s.back() == '0') s.pop_back();
    }
    return s;
}
} // namespace

MicroSnapshot micro_snapshot(const SpatialScene& scene, const Lasso& pick) {
    const Polygon p = polygon(pick);
    Graph graph;
    std::set<SpatialKey> frontier;
    for (const auto& [key, obj] : scene) {
        require(static_cast<unsigned>(key.kind) < kinds.size() && present(key.id));
        require((key.kind == SpatialKind::Copper) == obj.end.has_value());
        require(key.kind == SpatialKind::Net || obj.anchor.has_value());
        require(key.kind != SpatialKind::Net || obj.nets.empty());
        require(key.kind == SpatialKind::Component || obj.pins.empty());
        for (const auto& id : obj.nets) {
            SpatialKey net{SpatialKind::Net, id};
            require(scene.contains(net));
            graph[net].push_back(key);
            graph[key].push_back(net);
        }
        if (enclosed(p, pick, obj)) frontier.insert(key);
    }
    MicroSnapshot result;
    auto seen = frontier;
    for (unsigned hop = 0; hop <= pick.hops && !frontier.empty(); ++hop) {
        std::set<SpatialKey> next;
        for (const auto& key : frontier) {
            const auto& edges = graph[key];
            const auto line = row(key, scene.at(key), hop, edges, result);
            if (line.size() > pick.token_budget - result.json_lines.size()) {
                result.truncated = true;
                return result;
            }
            result.json_lines += line;
            result.distance.emplace(key, hop);
            if (hop < pick.hops)
                for (const auto& k : edges)
                    if (seen.insert(k).second) next.insert(k);
        }
        frontier = std::move(next);
    }
    return result;
}

std::optional<ProbeChip> probe_chip(const Probe& p, const MeasureProbe& measure) {
    if (!measure || p.board_sha256.size() != 64 ||
        p.board_sha256.find_first_not_of("0123456789abcdef") != std::string::npos ||
        !present(p.target) || p.from == p.to ||
        static_cast<unsigned>(p.tool) > static_cast<unsigned>(ProbeTool::CrossSection)) return {};
    auto reading = measure(p);
    if (!reading || !reading->verified || reading->probe != p ||
        !present(reading->source) || reading->value <= 0) return {};
    const auto amount = milli(reading->value);
    std::string label;
    switch (p.action) {
    case ProbeAction::ExplainInductance: label = "Why is this loop " + amount + " nH?"; break;
    case ProbeAction::CheckCreepage: label = "Check " + amount + " V creepage here"; break;
    case ProbeAction::SimulateRC: label = "Simulate this RC stage (" + amount + " ns)"; break;
    case ProbeAction::ExplainDistance: label = "Explain this " + amount + " um gap"; break;
    default: return {};
    }
    return ProbeChip{label, label + " Use the attached verified measurement.", *reading};
}

namespace {
template<class T>
void index_pins(std::map<std::string, PinComparison>& rows, const std::vector<T>& entries,
                std::optional<T> PinComparison::*field) {
    std::set<std::string> seen;
    for (const auto& entry : entries) {
        auto& r = rows[entry.pin_number];
        r.pin_number = entry.pin_number;
        if (seen.insert(entry.pin_number).second) r.*field = entry;
        else (r.*field).reset();
    }
}

bool identified(std::string_view label) {
    if (!present(label) || label == "?" || label == "-") return false;
    std::string normalized(label);
    for (auto& c : normalized)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return normalized != "unknown" && normalized != "unverified";
}

PinVerdict classify(const PinComparison& r, const std::map<std::string, PinComparison>& all) {
    if (!r.expected || !r.symbol || !r.pad || !identified(r.pin_number)) return PinVerdict::Unverified;
    const auto& d = *r.expected;
    const auto& s = *r.symbol;
    const auto& pad = *r.pad;
    if (!identified(d.pin_name) || !identified(d.expected_rail_or_role) || !identified(s.pin_name) ||
        !identified(s.rail_or_role) || !identified(pad.rail_or_role)) return PinVerdict::Unverified;
    if (d.thermal_pad_required && pad.thermal_vias == 0u) return PinVerdict::MissingThermalVia;
    // A swap needs reciprocal evidence, including swaps confined to the PCB.
    const auto& role = d.expected_rail_or_role;
    if (s.pin_name != d.pin_name || s.rail_or_role != role || pad.rail_or_role != role) {
        for (const auto& [number, other] : all) {
            if (!other.expected) continue;
            const auto& peer = *other.expected;
            auto exchanged = [&](const auto& a, const auto& b) {
                return a != role && a == peer.expected_rail_or_role && b == role;
            };
            if ((other.symbol && ((s.pin_name != d.pin_name && s.pin_name == peer.pin_name &&
                                    other.symbol->pin_name == d.pin_name) ||
                                   exchanged(s.rail_or_role, other.symbol->rail_or_role))) ||
                (other.pad && exchanged(pad.rail_or_role, other.pad->rail_or_role)))
                return PinVerdict::Swapped;
        }
        if (s.rail_or_role != role || pad.rail_or_role != role) return PinVerdict::WrongRail;
        return PinVerdict::Unverified;
    }
    if (d.thermal_pad_required && !pad.thermal_vias) return PinVerdict::Unverified;
    return PinVerdict::OK;
}
} // namespace

std::vector<PinComparison> verify_pinout(const std::vector<DatasheetPin>& datasheet,
                                         const std::vector<SymbolPin>& symbols,
                                         const std::vector<FootprintPad>& pads) {
    std::map<std::string, PinComparison> rows;
    index_pins(rows, datasheet, &PinComparison::expected);
    index_pins(rows, symbols, &PinComparison::symbol);
    index_pins(rows, pads, &PinComparison::pad);
    std::vector<PinComparison> result;
    for (auto& [number, row] : rows) row.verdict = classify(row, rows);
    for (auto& [number, row] : rows) result.push_back(std::move(row));
    return result;
}
} // namespace kr::gui_ai
