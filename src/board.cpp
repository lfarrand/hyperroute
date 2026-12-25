// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <stdexcept>

namespace kr {

bool Pad::on_layer(int layer) const {
    for (const auto& c : copper)
        if (c.layer == -1 || c.layer == layer) return true;
    return false;
}

int Board::layer_index(const std::string& n) const {
    for (std::size_t i = 0; i < layers.size(); ++i)
        if (layers[i].name == n) return static_cast<int>(i);
    return -1;
}

int Board::net_index(const std::string& n) const {
    for (std::size_t i = 0; i < nets.size(); ++i)
        if (nets[i].name == n) return static_cast<int>(i);
    return -1;
}

Box Board::outline_bbox() const {
    Box b;
    for (const auto& poly : boundaries)
        for (auto p : poly) b.add(p);
    return b;
}

bool Board::inside_outline(Vec2 p) const {
    bool inside = false;
    for (const auto& poly : boundaries)
        if (poly.size() >= 3 && point_in_polygon(p, poly)) inside = !inside;
    return inside;
}

double Board::dist_to_outline(Vec2 p) const {
    double best = 1e300;
    for (const auto& poly : boundaries)
        if (!poly.empty()) best = std::min(best, dist_point_polyline_closed(p, poly));
    return best;
}

const char* pad_place_text(PadPlace place) {
    switch (place) {
        case PadPlace::Outside: return "outside the board outline";
        case PadPlace::AcrossEdge: return "across the board outline";
        case PadPlace::InCutout: return "in a cut-out of the board";
        case PadPlace::OnBoard: break;
    }
    return "";
}

namespace {
// A point of the shape, to tell which side of the outline a shape that touches no edge is on.
bool shape_point(const Shape& s, Vec2& out) {
    if (s.kind == Shape::Kind::Polygon) {
        if (s.pts.empty()) return false;
        out = s.pts[0];
        return true;
    }
    out = s.a;
    return true;
}
}  // namespace

PadPlace Board::pad_place(const Pad& pad) const {
    if (boundaries.empty()) return PadPlace::OnBoard;
    std::vector<Shape> point;  // a pad with no copper: its position
    if (pad.copper.empty()) point.push_back(Shape::circle(pad.pos, 0));
    bool any_in = false, any_out = false, edge = false, cut = false;
    auto judge = [&](const Shape& s) {
        Vec2 at;
        if (!shape_point(s, at)) return;
        const Box bb = s.bbox().inflated(kZeroGap);
        for (const auto& poly : boundaries) {
            const std::size_t n = poly.size();
            for (std::size_t i = 0; i < n && !edge; ++i) {
                const Vec2 a = poly[i], b = poly[(i + 1) % n];
                if (std::max(a.x, b.x) < bb.x0 || std::min(a.x, b.x) > bb.x1 || std::max(a.y, b.y) < bb.y0 ||
                    std::min(a.y, b.y) > bb.y1)
                    continue;
                if (dist_segment_shape(a, b, s) <= kZeroGap) edge = true;
            }
        }
        // Clear of every edge, so the whole shape is on the side its point is on.
        if (!edge) (inside_outline(at) ? any_in : any_out) = true;
        for (const auto& c : cutouts)
            if (dist_shape_shape(s, c) <= kZeroGap) cut = true;
    };
    for (const auto& c : pad.copper) judge(c.shape);
    for (const auto& s : point) judge(s);
    if (edge || (any_in && any_out)) return PadPlace::AcrossEdge;
    if (any_out) return PadPlace::Outside;
    if (cut) return PadPlace::InCutout;
    return PadPlace::OnBoard;
}

int exclude_part_terminals(Board& board, const std::set<std::string>& refs) {
    // Keep all indices stable for fixed copper, planes and the verifier. A pad
    // with no net blocks new copper even on the net it used to belong to.
    for (auto& pad : board.pads)
        if (refs.contains(pad.ref)) pad.net = -1;

    int skipped = 0;
    for (auto& net : board.nets) {
        int before = 0, after = 0;
        std::erase_if(net.pads, [&](int index) {
            const auto& pad = board.pads[index];
            const bool excluded = refs.contains(pad.ref);
            if (board.pad_place(pad) == PadPlace::OnBoard) {
                ++before;
                if (!excluded) ++after;
            }
            return excluded;
        });
        if (before >= 2 && after < 2) ++skipped;
    }
    return skipped;
}

double Board::units_per_um() const {
    double um = unit_to_um(resolution_unit);
    return um > 0 ? resolution_value / um : resolution_value;
}

bool glob_match(const std::string& pattern, const std::string& text, bool case_sensitive) {
    auto same = [case_sensitive](char a, char b) {
        if (case_sensitive) return a == b;
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    // Iterative wildcard match with single-star backtracking: linear in practice.
    std::size_t p = 0, t = 0, star = std::string::npos, mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] != '*' && (pattern[p] == '?' || same(pattern[p], text[t]))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

// KiCad gives a net in several net classes a composite class "A,B" in the DSN, and its DRC
// treats NetClass == 'A' as true for it: a class pattern matches the whole name or any part.
namespace {
// One class name against a rule's pattern. KiCad's DSN export renames the Default class to
// kicad_default, while its rules (and the project) still call it Default: accept either.
bool one_class_matches(const std::string& pattern, const std::string& name) {
    return glob_match(pattern, name) || (glob_match("kicad_default", name) && glob_match(pattern, "Default"));
}
}  // namespace

bool class_matches(const std::string& pattern, const std::string& class_name) {
    if (one_class_matches(pattern, class_name)) return true;
    std::size_t start = 0;
    while (start <= class_name.size()) {
        std::size_t comma = class_name.find(',', start);
        if (comma == std::string::npos) comma = class_name.size();
        if (comma > start && one_class_matches(pattern, class_name.substr(start, comma - start))) return true;
        start = comma + 1;
    }
    return false;
}

std::vector<std::string> apply_rule_floors(Board& board, const std::vector<RuleFloor>& floors) {
    for (const auto& f : floors)
        if (!valid_length_um(f.width) || !valid_length_um(f.clearance))
            throw std::invalid_argument("rule floor length is out of range");
    std::vector<std::string> warnings;
    for (const auto& f : floors) {
        const bool cls = f.target == RuleFloor::Target::Class;
        int matched = 0;
        for (auto& net : board.nets) {
            if (cls ? !class_matches(f.pattern, net.class_name) : !glob_match(f.pattern, net.name)) continue;
            ++matched;
            if (f.width > 0) {
                net.width = std::max(net.width > 0 ? net.width : board.default_width, f.width);
                net.min_width = std::max(net.min_width, f.width);
            }
            if (f.clearance > 0) net.clearance = std::max(net.clearance, f.clearance);
        }
        if (matched == 0) warnings.push_back(std::string(cls ? "net class '" : "net '") + f.pattern + "' matches no net; its rule floor is unused");
    }
    return warnings;
}

void apply_protected_areas(Board& board, const std::vector<ProtectedArea>& areas) {
    if (areas.empty()) return;
    std::map<std::string, int> resolved;
    for (const auto& area : areas) {
        if (area.zone.empty()) throw std::invalid_argument("protected area zone name must not be empty");
        if (area.net.empty()) throw std::invalid_argument("protected area '" + area.zone + "': net name must not be empty");
        const int ni = board.net_index(area.net);
        if (ni < 0) throw std::invalid_argument("protected area '" + area.zone + "': unknown net '" + area.net + "'");
        auto [it, inserted] = resolved.emplace(area.zone, ni);
        if (!inserted && it->second != ni) {
            throw std::invalid_argument("protected area '" + area.zone + "' permits conflicting nets '" +
                                        board.nets[static_cast<std::size_t>(it->second)].name + "' and '" + area.net + "'");
        }
        bool found = false;
        for (const auto& ko : board.keepouts) {
            if (ko.kind != Keepout::Kind::Mask && ko.name == area.zone) {
                found = true;
                break;
            }
        }
        if (!found) throw std::invalid_argument("unknown zone '" + area.zone + "'");
    }
    for (auto& ko : board.keepouts) {
        if (ko.kind == Keepout::Kind::Mask) continue;
        auto it = resolved.find(ko.name);
        if (it == resolved.end()) continue;
        ko.kind = Keepout::Kind::All;
        ko.allowed_net = it->second;
    }
}

double unit_to_um(const std::string& unit) {
    if (unit == "um") return 1.0;
    if (unit == "mm") return 1000.0;
    if (unit == "cm") return 10000.0;
    if (unit == "mil") return 25.4;
    if (unit == "inch") return 25400.0;
    return 0.0;
}

}  // namespace kr
