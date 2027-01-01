// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/exact_geometry.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace kr::exact {

namespace {

// An unsigned integer of 320 bits, least significant limb first. A coordinate difference is less
// than 2^64, thus a cross product is less than 2^129 and its square is less than 2^258.
// MSVC has no 128-bit integer. These limbs give the same steps on each compiler.
constexpr std::size_t kLimbs = 10;
struct Wide {
    std::array<std::uint32_t, kLimbs> limb{};
};

Wide wide(std::uint64_t v) {
    Wide r;
    r.limb[0] = static_cast<std::uint32_t>(v);
    r.limb[1] = static_cast<std::uint32_t>(v >> 32);
    return r;
}

std::strong_ordering compare(const Wide& a, const Wide& b) {
    for (std::size_t i = kLimbs; i-- > 0;)
        if (a.limb[i] != b.limb[i]) return a.limb[i] <=> b.limb[i];
    return std::strong_ordering::equal;
}

Wide add(const Wide& a, const Wide& b) {
    Wide r;
    std::uint64_t carry = 0;
    for (std::size_t i = 0; i < kLimbs; ++i) {
        carry += std::uint64_t{a.limb[i]} + b.limb[i];
        r.limb[i] = static_cast<std::uint32_t>(carry);
        carry >>= 32;
    }
    return r;
}

// a must not be less than b.
Wide subtract(const Wide& a, const Wide& b) {
    Wide r;
    std::uint64_t borrow = 0;
    for (std::size_t i = 0; i < kLimbs; ++i) {
        const std::uint64_t v = std::uint64_t{a.limb[i]} - b.limb[i] - borrow;
        r.limb[i] = static_cast<std::uint32_t>(v);
        borrow = v >> 63;
    }
    return r;
}

Wide multiply(const Wide& a, const Wide& b) {
    Wide r;
    for (std::size_t i = 0; i < kLimbs; ++i) {
        if (a.limb[i] == 0) continue;
        std::uint64_t carry = 0;
        for (std::size_t j = 0; i + j < kLimbs; ++j) {
            carry += std::uint64_t{a.limb[i]} * b.limb[j] + r.limb[i + j];
            r.limb[i + j] = static_cast<std::uint32_t>(carry);
            carry >>= 32;
        }
    }
    return r;
}

struct Signed {
    bool negative = false;
    Wide size;
};

int sign(const Signed& v) {
    if (compare(v.size, Wide{}) == 0) return 0;
    return v.negative ? -1 : 1;
}

Signed add(const Signed& a, const Signed& b) {
    if (a.negative == b.negative) return {a.negative, add(a.size, b.size)};
    if (compare(a.size, b.size) >= 0) return {a.negative, subtract(a.size, b.size)};
    return {b.negative, subtract(b.size, a.size)};
}

// to - from needs 65 bits with its sign. The size alone always fits in 64 bits.
struct Difference {
    bool negative;
    std::uint64_t size;
};

Difference difference(std::int64_t from, std::int64_t to) {
    const auto f = static_cast<std::uint64_t>(from), t = static_cast<std::uint64_t>(to);
    return to < from ? Difference{true, f - t} : Difference{false, t - f};
}

Signed product(Difference a, Difference b) {
    return {a.negative != b.negative, multiply(wide(a.size), wide(b.size))};
}

// (b - a) x (p - a)
Signed cross(Point a, Point b, Point p) {
    Signed right = product(difference(a.y, b.y), difference(a.x, p.x));
    right.negative = !right.negative;
    return add(product(difference(a.x, b.x), difference(a.y, p.y)), right);
}

// (b - a) . (p - a)
Signed dot(Point a, Point b, Point p) {
    return add(product(difference(a.x, b.x), difference(a.x, p.x)),
               product(difference(a.y, b.y), difference(a.y, p.y)));
}

Wide distance2(Point a, Point b) { return dot(a, b, b).size; }

// The square root, rounded down. v is less than 2^129, thus the root is less than 2^65.
Wide root(const Wide& v) {
    Wide r;
    for (int bit = 64; bit >= 0; --bit) {
        Wide trial = r;
        trial.limb[static_cast<std::size_t>(bit / 32)] |= std::uint32_t{1} << (bit % 32);
        if (compare(multiply(trial, trial), v) <= 0) r = trial;
    }
    return r;
}

Wide length(const std::vector<Point>& path) {
    Wide sum;
    for (std::size_t i = 1; i < path.size(); ++i) sum = add(sum, root(distance2(path[i - 1], path[i])));
    return sum;
}

}  // namespace

int orientation(Point a, Point b, Point p) { return sign(cross(a, b, p)); }

int incircle(Point a, Point b, Point c, Point p) {
    // Expand the determinant about p. Each term needs at most 258 bits.
    auto term = [p](Point x, Point y, Point z) {
        Signed v = cross(p, y, z);
        v.size = multiply(v.size, distance2(p, x));
        return v;
    };
    return sign(add(add(term(a, b, c), term(b, c, a)), term(c, a, b)));
}

Crossing crossing(Point a, Point b, Point c, Point d) {
    const int abc = orientation(a, b, c), abd = orientation(a, b, d);
    const int cda = orientation(c, d, a), cdb = orientation(c, d, b);
    if (abc == 0 && abd == 0 && cda == 0 && cdb == 0) {
        // All four points are on one line. The order by x, then by y, is an order along that line.
        const Point first = std::max(std::min(a, b), std::min(c, d));
        const Point last = std::min(std::max(a, b), std::max(c, d));
        if (last < first) return Crossing::Apart;
        return first == last ? Crossing::Touch : Crossing::Overlap;
    }
    if (abc * abd > 0 || cda * cdb > 0) return Crossing::Apart;
    return abc * abd < 0 && cda * cdb < 0 ? Crossing::Cross : Crossing::Touch;
}

Contact contact(Point a, Point b, Point centre, std::int64_t radius) {
    if (radius < 0) throw std::invalid_argument("exact contact: the radius is negative");
    const Wide r = wide(static_cast<std::uint64_t>(radius));
    Wide distance, limit = multiply(r, r);
    if (sign(dot(a, b, centre)) <= 0) {
        distance = distance2(a, centre);
    } else if (sign(dot(b, a, centre)) <= 0) {
        distance = distance2(b, centre);
    } else {
        // The nearest point is inside the segment. Its distance is |cross| / |ab|. Multiply both
        // sides by |ab|^2 to prevent a division.
        const Wide area = cross(a, b, centre).size;
        distance = multiply(area, area);
        limit = multiply(limit, distance2(a, b));
    }
    const auto order = compare(distance, limit);
    if (order == 0) return Contact::Tangent;
    return order < 0 ? Contact::Inside : Contact::Apart;
}

void order_candidates(std::vector<Candidate>& candidates) {
    std::vector<std::pair<Wide, Candidate>> keyed;
    keyed.reserve(candidates.size());
    for (auto& c : candidates) {
        const Wide key = length(c.path);
        keyed.emplace_back(key, std::move(c));
    }
    std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) {
        if (const auto order = compare(a.first, b.first); order != 0) return order < 0;
        if (const int order = a.second.net.compare(b.second.net); order != 0) return order < 0;
        return a.second.path < b.second.path;
    });
    for (std::size_t i = 0; i < keyed.size(); ++i) candidates[i] = std::move(keyed[i].second);
}

}  // namespace kr::exact
