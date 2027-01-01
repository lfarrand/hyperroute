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

} // namespace kr::hrproof::wide
