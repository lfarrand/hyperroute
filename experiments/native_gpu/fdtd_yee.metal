// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <metal_stdlib>
using namespace metal;

// Metal has no double. Keep the binary64 bits in a ulong and round each
// operation separately. Three low bits retain guard, round and sticky.
constant ulong sign_mask = 1ul << 63;
constant ulong one_bit = 1ul << 52;
constant ulong infinity_bits = 2047ul << 52;
constant ulong invalid_bits = infinity_bits | (one_bit >> 1);

struct Number {
    ulong mantissa;
    int exponent;
};

// The input magnitude is finite and nonzero. Normalize subnormal values.
Number unpack(ulong magnitude) {
    int exponent = int(magnitude >> 52);
    if (exponent) return {(magnitude & (one_bit - 1)) | one_bit, exponent};
    int shift = int(clz(magnitude)) - 11;
    return {magnitude << shift, 1 - shift};
}

ulong shift_sticky(ulong bits, int shift) {
    if (!shift) return bits;
    if (shift >= 64) return ulong(bits != 0);
    return (bits >> shift) | ulong((bits << (64 - shift)) != 0);
}

// The leading bit is at bit 55. Round to nearest, ties to even. Addition
// carries a rounded significand into the next exponent, including at zero.
ulong pack(ulong s, int exponent, ulong bits) {
    if (exponent >= 2047) return s | infinity_bits;
    if (exponent < 1) {
        bits = shift_sticky(bits, 1 - exponent);
        exponent = 1;
    }
    ulong rounded = (bits + 3 + ((bits >> 3) & 1)) >> 3;
    return s | ((ulong(exponent - 1) << 52) + rounded);
}

ulong plus64(ulong a, ulong b) {
    if ((a & ~sign_mask) < (b & ~sign_mask)) {
        ulong t = a;
        a = b;
        b = t;
    }
    ulong x = a & ~sign_mask, y = b & ~sign_mask;
    ulong s = a & sign_mask;
    bool subtract = ((a ^ b) & sign_mask) != 0;
    if (x >= infinity_bits) return subtract && x == y ? invalid_bits : a;
    if (subtract && x == y) return 0;
    if (!y) return a;
    Number u = unpack(x), v = unpack(y);
    ulong hi = u.mantissa << 3;
    ulong lo = shift_sticky(v.mantissa << 3, u.exponent - v.exponent);
    ulong bits = subtract ? hi - lo : hi + lo;
    int shift = int(clz(bits)) - 8;
    if (shift < 0) bits = shift_sticky(bits, 1);
    else bits <<= shift;
    return pack(s, u.exponent - shift, bits);
}

ulong times64(ulong a, ulong b) {
    ulong x = a & ~sign_mask, y = b & ~sign_mask, s = (a ^ b) & sign_mask;
    if (x > infinity_bits || y > infinity_bits) return invalid_bits;
    if (x == infinity_bits || y == infinity_bits) return x && y ? s | infinity_bits : invalid_bits;
    if (!x || !y) return s;
    Number u = unpack(x), v = unpack(y);
    ulong hi = mulhi(u.mantissa, v.mantissa);
    ulong lo = u.mantissa * v.mantissa;
    // The leading bit of the 106-bit product is at position 104 or 105.
    int carry = int(hi >> 41);
    int shift = 49 + carry;
    ulong bits = (hi << (64 - shift)) | shift_sticky(lo, shift);
    return pack(s, u.exponent + v.exponent - 1023 + carry, bits);
}

// Grid spacing is finite and positive. Generate the guard and round bits
// by long division. Any remainder contributes to the sticky bit.
ulong divide_spacing(ulong a, ulong spacing) {
    ulong x = a & ~sign_mask;
    if (!x || x >= infinity_bits) return a;
    Number u = unpack(x), v = unpack(spacing);
    int shift = int(u.mantissa < v.mantissa);
    ulong remainder = u.mantissa << shift;
    ulong quotient = 0;
    for (int i = 0; i < 55; ++i) {
        bool take = remainder >= v.mantissa;
        quotient = (quotient << 1) | ulong(take);
        remainder = (remainder - (take ? v.mantissa : 0)) << 1;
    }
    return pack(a & sign_mask, u.exponent - v.exponent + 1023 - shift,
                (quotient << 1) | ulong(remainder != 0));
}

struct Difference { ulong hi, lo, spacing, a, b; };
struct Coefficients { ulong scale; Difference u, v; };
struct Span { ulong start, length, coefficient, history; };

ulong derivative(device ulong* data, ulong base, Difference d, ulong history) {
    constexpr ulong wall = 0x7ffffffffffffffful;
    ulong hi = d.hi == wall ? 0 : data[base + d.hi];
    ulong lo = d.lo == wall ? 0 : data[base + d.lo];
    ulong value = divide_spacing(plus64(hi, lo ^ sign_mask), d.spacing);
    if (!(d.a & ~sign_mask)) return value;
    ulong psi = plus64(times64(d.b, data[history]), times64(d.a, value));
    data[history] = psi;
    return plus64(value, psi);
}

kernel void update_spans(device ulong* data [[buffer(0)]], device const Span* spans [[buffer(1)]],
                         device const Coefficients* table [[buffer(2)]], constant ulong& nodes [[buffer(3)]],
                         uint index [[threadgroup_position_in_grid]], uint lane [[thread_index_in_threadgroup]]) {
    Span s = spans[index];
    Coefficients c = table[s.coefficient];
    for (ulong i = lane; i < s.length; i += 64) {
        ulong base = s.start % nodes + i;
        ulong u = derivative(data, base, c.u, s.history + i);
        ulong v = derivative(data, base, c.v, s.history + s.length + i);
        ulong delta = times64(c.scale, plus64(u, v ^ sign_mask));
        data[s.start + i] = plus64(data[s.start + i], delta);
    }
}

kernel void add_phasors(device ulong* terms [[buffer(0)]], constant ulong& count [[buffer(1)]],
                        uint i [[thread_position_in_grid]]) {
    if (i >= count) return;
    ulong total = terms[count + i];
    ulong y = plus64(terms[i], terms[2 * count + i] ^ sign_mask);
    ulong next = plus64(total, y);
    terms[2 * count + i] = plus64(plus64(next, total ^ sign_mask), y ^ sign_mask);
    terms[count + i] = next;
}
