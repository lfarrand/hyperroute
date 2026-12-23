// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Test reference for kr/exact_geometry.hpp. It solves for the common point or the nearest point as
// an exact fraction. It shares no code, number format or formula with src/exact_geometry.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace exact_reference {

// A signed integer in base 2^26. Each digit except the last is from 0 to 2^26 - 1. The last digit
// is not zero and holds the sign. The largest value here is less than 2^390.
class Int {
public:
    Int(std::int64_t v = 0) {  // NOLINT: the formulas below use plain numbers
        digit_[0] = v;
        size_ = 1;
        settle();
    }
    friend Int operator+(const Int& a, const Int& b) { return combine(a, b, 1); }
    friend Int operator-(const Int& a, const Int& b) { return combine(a, b, -1); }
    friend Int operator*(const Int& a, const Int& b) {
        Int r;
        if (a.size_ == 0 || b.size_ == 0) return r;
        r.size_ = a.size_ + b.size_ - 1;
        if (r.size_ > kDigits) throw std::overflow_error("exact reference integer");
        for (std::size_t i = 0; i < a.size_; ++i)
            for (std::size_t j = 0; j < b.size_; ++j) r.digit_[i + j] += a.digit_[i] * b.digit_[j];
        r.settle();
        return r;
    }
    int sign() const {
        if (size_ == 0) return 0;
        return digit_[size_ - 1] < 0 ? -1 : 1;
    }

private:
    static constexpr std::size_t kDigits = 16;
    static constexpr std::int64_t kBase = std::int64_t{1} << 26;

    static Int combine(const Int& a, const Int& b, int factor) {
        Int r;
        r.size_ = std::max(a.size_, b.size_);
        for (std::size_t i = 0; i < r.size_; ++i) r.digit_[i] = a.digit_[i] + factor * b.digit_[i];
        r.settle();
        return r;
    }
    void settle() {
        for (std::size_t i = 0; i < size_; ++i) {
            const std::int64_t v = digit_[i];
            if (i + 1 == size_ && v > -kBase && v < kBase) break;
            const std::int64_t carry = v >> 26;  // rounds down, also for a negative value
            digit_[i] = v - carry * kBase;
            if (i + 1 == size_) {
                if (size_ == kDigits) throw std::overflow_error("exact reference integer");
                ++size_;
            }
            digit_[i + 1] += carry;
        }
        while (size_ > 0 && digit_[size_ - 1] == 0) --size_;
    }

    std::array<std::int64_t, kDigits> digit_{};
    std::size_t size_ = 0;
};

inline int compare(const Int& a, const Int& b) { return (a - b).sign(); }

struct Fraction {
    Int n, d;  // d is more than zero
    Fraction(Int top, Int bottom) : n(top), d(bottom) {
        if (d.sign() == 0) throw std::domain_error("exact reference fraction");
        if (d.sign() < 0) {
            n = Int(0) - n;
            d = Int(0) - d;
        }
    }
};
inline int compare(const Fraction& a, const Fraction& b) { return compare(a.n * b.d, b.n * a.d); }

struct Vec {
    Int x, y;
};
inline Vec operator-(const Vec& a, const Vec& b) { return {a.x - b.x, a.y - b.y}; }
inline Int dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y; }
inline Int det(const Vec& a, const Vec& b) { return a.x * b.y - a.y * b.x; }
inline bool zero(const Vec& a) { return a.x.sign() == 0 && a.y.sign() == 0; }

// The determinant of three points, with no subtraction of coordinates.
inline int orientation(const Vec& a, const Vec& b, const Vec& p) {
    return (det(a, b) + det(b, p) + det(p, a)).sign();
}

enum Crossing { Apart, Touch, Cross, Overlap };

// Solve a + t u = c + s v.
inline Crossing crossing(Vec a, Vec b, Vec c, Vec d) {
    Vec u = b - a, v = d - c, w = c - a;
    const Fraction zero_part(0, 1), one(1, 1);
    const Int bottom = det(u, v);
    if (bottom.sign() != 0) {
        const Fraction t(det(w, v), bottom), s(det(w, u), bottom);
        const int t0 = compare(t, zero_part), t1 = compare(t, one);
        const int s0 = compare(s, zero_part), s1 = compare(s, one);
        if (t0 < 0 || t1 > 0 || s0 < 0 || s1 > 0) return Apart;
        return t0 == 0 || t1 == 0 || s0 == 0 || s1 == 0 ? Touch : Cross;
    }
    if (zero(u)) {
        if (zero(v)) return zero(w) ? Touch : Apart;
        std::swap(a, c);
        std::swap(b, d);
        std::swap(u, v);
        w = c - a;
    }
    // The two segments are parallel, or cd is a point. Find the part of ab that cd covers.
    if (det(u, w).sign() != 0) return Apart;
    const Int length2 = dot(u, u);
    Fraction low(dot(w, u), length2), high(dot(d - a, u), length2);
    if (compare(high, low) < 0) std::swap(low, high);
    if (compare(low, zero_part) < 0) low = zero_part;
    if (compare(high, one) > 0) high = one;
    const int order = compare(low, high);
    if (order > 0) return Apart;
    return order == 0 ? Touch : Overlap;
}

// The sign of the distance from p to ab minus the radius. Find the nearest point first.
inline int distance_minus(const Vec& a, const Vec& b, const Vec& p, const Int& radius) {
    const Vec u = b - a, w = p - a;
    Fraction t(0, 1);
    if (!zero(u)) t = Fraction(dot(w, u), dot(u, u));
    if (compare(t, Fraction(0, 1)) < 0) t = Fraction(0, 1);
    if (compare(t, Fraction(1, 1)) > 0) t = Fraction(1, 1);
    const Vec gap{w.x * t.d - u.x * t.n, w.y * t.d - u.y * t.n};  // times t.d
    return compare(Fraction(dot(gap, gap), t.d * t.d), Fraction(radius * radius, 1));
}

}  // namespace exact_reference
