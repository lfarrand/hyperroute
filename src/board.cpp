// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board.hpp"
// SCRATCH (plan item 2, red check): hyperroute 0.1.0

#include <algorithm>
#include <cctype>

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

double unit_to_um(const std::string& unit) {
    if (unit == "um") return 1.0;
    if (unit == "mm") return 1000.0;
    if (unit == "cm") return 10000.0;
    if (unit == "mil") return 25.4;
    if (unit == "inch") return 25400.0;
    return 0.0;
}

}  // namespace kr

namespace kr {
// SCRATCH (plan item 2, red check): C4244 on MSVC, silent on GCC and Clang without -Wconversion.
int scratch_truncate(double v) {
    int i = v;
    return i;
}
}  // namespace kr
