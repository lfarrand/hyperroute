// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>

namespace kr::hrproof::wide {

using U = std::uint64_t;
using I = std::int64_t;

struct UInt128 {
    U high, low;
    auto operator<=>(const UInt128&) const = default;
};

// Multiply four 32-bit limbs. Each partial sum fits in 64 bits.
constexpr UInt128 multiply(U a, U b) {
    constexpr U mask = 0xffffffff;
    const U lo = (a & mask) * (b & mask);
    const U mid = (a >> 32) * (b & mask) + (lo >> 32);
    const U carry = (a & mask) * (b >> 32) + (mid & mask);
    return {(a >> 32) * (b >> 32) + (mid >> 32) + (carry >> 32),
            (carry << 32) | (lo & mask)};
}

constexpr U magnitude(I n) {
    return n < 0 ? U{0} - static_cast<U>(n) : static_cast<U>(n);
}

struct Int128 {
    bool negative;
    UInt128 absolute;

    constexpr bool operator<(const Int128& other) const {
        if (negative != other.negative) return negative;
        return negative ? absolute > other.absolute : absolute < other.absolute;
    }
};

constexpr Int128 product(I a, I b) {
    return {a != 0 && b != 0 && (a < 0) != (b < 0), multiply(magnitude(a), magnitude(b))};
}

struct UInt192 {
    U high, middle, low;
    auto operator<=>(const UInt192&) const = default;
};

constexpr UInt192 times(UInt128 a, U b) {
    const auto lo = multiply(a.low, b), hi = multiply(a.high, b);
    const U mid = hi.low + lo.high;
    return {hi.high + (mid < hi.low), mid, lo.low};
}

// Return ceil(radius * sqrt(norm2 - dot^2 / length2)).
// For a cone, remove the component along its axis. Compare the squares
// after multiplication by length2. No division or angle rounding is necessary.
inline I radial(I radius, I norm2, I dot = 0, I length2 = 1) {
    const auto rr = static_cast<U>(radius * radius);
    const auto full = multiply(rr, static_cast<U>(norm2));
    const auto axial = times(multiply(magnitude(dot), magnitude(dot)), rr);
    I low = -1, high = radius * 2'000'000;
    while (high - low > 1) {
        const I mid = (high + low) / 2;
        const auto m = multiply(static_cast<U>(mid), static_cast<U>(mid));
        if (m >= full) {
            high = mid;
            continue;
        }
        const UInt128 diff{full.high - m.high - (full.low < m.low), full.low - m.low};
        if (times(diff, static_cast<U>(length2)) <= axial) high = mid;
        else low = mid;
    }
    return high;
}

} // namespace kr::hrproof::wide
