// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Test reference for convex solids and strokes. No router types or floating point.
#pragma once

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace clearance_reference {

using Nm = std::int64_t;

struct Point {
    Nm x, y;
};

inline Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
inline Nm dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
inline Nm det(Point a, Point b) { return a.x * b.y - a.y * b.x; }

struct Edge {
    Point a, b;
};

// One point, two endpoints or a counterclockwise convex polygon, expanded by a disk.
struct Solid {
    std::vector<Point> core;
    Nm radius;
};

// Each difference is at most 24,000 nm. A dot product or determinant is at most
// 2 * 24,000^2. Its square and the scaled limit below fit in signed 64 bits.
// Check the inputs before subtraction. Large translations belong in the adapter.
inline void check(Point a) {
    if (a.x < -12000 || a.x > 12000 || a.y < -12000 || a.y > 12000)
        throw std::out_of_range("clearance reference coordinate");
}

struct Squared {
    Nm numerator, denominator;

    // Return the sign of distance minus limit. Keep equality separate for each API.
    int compare(Nm limit) const {
        if (limit < 0 || limit > 24000) throw std::out_of_range("clearance reference limit");
        const Nm rhs = limit * limit * denominator;
        return (numerator > rhs) - (numerator < rhs);
    }
};

inline Squared distance2(Point p, Edge e) {
    check(p);
    check(e.a);
    check(e.b);
    const Point u = e.b - e.a;
    const Point v = p - e.a;
    const Nm along = dot(u, v);
    if (along <= 0) return {dot(v, v), 1}; // Includes a point edge.
    const Nm length2 = dot(u, u);
    if (along >= length2) return {dot(p - e.b, p - e.b), 1};
    const Nm area = det(u, v);
    return {area * area, length2};
}

// Solve a + t u = c + s v and compare both rational parameters with [0,1].
inline bool meet(Edge e, Edge f) {
    check(e.a);
    check(e.b);
    check(f.a);
    check(f.b);
    const Point u = e.b - e.a, v = f.b - f.a, w = f.a - e.a;
    const Nm d = det(u, v);
    if (d == 0)
        return distance2(e.a, f).numerator == 0 || distance2(e.b, f).numerator == 0 ||
               distance2(f.a, e).numerator == 0 || distance2(f.b, e).numerator == 0;
    const auto in_range = [d](Nm n) { return n >= std::min<Nm>(0, d) && n <= std::max<Nm>(0, d); };
    return in_range(det(w, v)) && in_range(det(w, u));
}

inline Edge edge(const Solid& s, std::size_t i) {
    return {s.core[i], s.core[(i + 1) % s.core.size()]};
}

inline bool contains(const Solid& s, Point p) {
    if (s.core.size() < 3) return false;
    for (std::size_t i = 0; i < s.core.size(); ++i) {
        const auto e = edge(s, i);
        if (det(e.b - e.a, p - e.a) < 0) return false;
    }
    return true;
}

// For disjoint segments a minimum occurs at an endpoint of at least one segment.
// A positive clearance also makes any intersection or containment a violation.
inline int compare(const Solid& a, const Solid& b, Nm clearance) {
    for (const auto* s : {&a, &b}) {
        if (s->core.empty() || s->radius < 0 || s->radius > 8000)
            throw std::out_of_range("clearance reference solid");
        for (auto p : s->core) check(p);
    }
    if (clearance <= 0 || clearance > 8000) throw std::out_of_range("clearance reference gap");
    if (contains(a, b.core.front()) || contains(b, a.core.front())) return -1;
    const Nm limit = clearance + a.radius + b.radius;
    int result = 1;
    for (std::size_t i = 0; i < a.core.size(); ++i) {
        const auto e = edge(a, i);
        for (std::size_t j = 0; j < b.core.size(); ++j) {
            const auto f = edge(b, j);
            if (meet(e, f)) return -1;
            result = std::min({result, distance2(e.a, f).compare(limit), distance2(f.a, e).compare(limit)});
        }
    }
    return result;
}

}  // namespace clearance_reference
